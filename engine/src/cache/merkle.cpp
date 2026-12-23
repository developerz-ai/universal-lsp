#include "engine/cache/merkle.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <set>

namespace ulsp::cache {
namespace {

std::string parent_of(std::string_view path) {
    if (path.ends_with('/')) {
        path.remove_suffix(1);
    }
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash + 1));
}

bool is_dir(std::string_view path) {
    return path.empty() || path.ends_with('/');
}

} // namespace

MerkleTree MerkleTree::build(const std::vector<MerkleLeaf>& leaves) {
    // dir -> (child path -> hash); std::map keeps children in name order.
    std::map<std::string, std::map<std::string, core::Hash128>, std::greater<>> dirs;
    dirs[""];
    MerkleTree tree;
    std::set<std::string_view> seen;
    for (const MerkleLeaf& leaf : leaves) {
        if (leaf.path.empty() || is_dir(leaf.path) || !seen.insert(leaf.path).second) {
            throw core::InvariantError("cache::MerkleTree::build",
                                       "leaf '" + leaf.path + "' is empty, a directory or repeated",
                                       "pass each live file once");
        }
        dirs[parent_of(leaf.path)][leaf.path] = leaf.hash;
        for (std::string dir = parent_of(leaf.path); !dir.empty();) {
            std::string up = parent_of(dir);
            dirs[up].try_emplace(dir); // hash filled bottom-up below
            dirs[dir];
            dir = std::move(up);
        }
        tree.entries_.push_back({leaf.path, leaf.hash});
    }
    // A directory sorts after its parent's prefix, so std::greater visits
    // every child directory before its parent: children are hashed first.
    std::map<std::string, core::Hash128, std::less<>> dir_hash;
    for (auto& [dir, children] : dirs) {
        std::string bytes;
        for (const auto& [child, hash] : children) {
            const core::Hash128 h = is_dir(child) ? dir_hash.at(child) : hash;
            bytes += child;
            bytes += '\0';
            bytes.append(reinterpret_cast<const char*>(&h), sizeof(h));
        }
        dir_hash[dir] = core::hash128(bytes);
    }
    for (const auto& [dir, hash] : dir_hash) {
        tree.entries_.push_back({dir, hash});
    }
    std::sort(tree.entries_.begin(), tree.entries_.end(),
              [](const Entry& a, const Entry& b) { return a.path < b.path; });
    return tree;
}

MerkleTree MerkleTree::from_entries(std::vector<Entry> entries) {
    if (!std::is_sorted(entries.begin(), entries.end(),
                        [](const Entry& a, const Entry& b) { return a.path < b.path; }) ||
        entries.empty() || !entries.front().path.empty()) {
        throw core::InvariantError("cache::MerkleTree::from_entries",
                                   "entries unsorted or without the root",
                                   "restore exactly what entries() returned");
    }
    MerkleTree tree;
    tree.entries_ = std::move(entries);
    return tree;
}

core::Hash128 MerkleTree::root() const noexcept {
    return entries_.empty() ? core::Hash128{} : entries_.front().hash;
}

const MerkleTree::Entry* MerkleTree::find(std::string_view path) const {
    const auto it = std::lower_bound(entries_.begin(), entries_.end(), path,
                                     [](const Entry& e, std::string_view p) { return e.path < p; });
    return it != entries_.end() && it->path == path ? &*it : nullptr;
}

std::vector<std::string_view> MerkleTree::children(std::string_view dir) const {
    std::vector<std::string_view> out;
    auto it = std::upper_bound(entries_.begin(), entries_.end(), dir,
                               [](std::string_view p, const Entry& e) { return p < e.path; });
    for (; it != entries_.end() && std::string_view(it->path).starts_with(dir); ++it) {
        const std::string_view rest = std::string_view(it->path).substr(dir.size());
        const auto slash = rest.find('/');
        if (slash == std::string_view::npos || slash + 1 == rest.size()) {
            out.push_back(it->path);
        }
    }
    return out;
}

std::pair<std::vector<std::string>, std::size_t> MerkleTree::diff(const MerkleTree& a,
                                                                  const MerkleTree& b) {
    std::set<std::string> changed;
    std::size_t compared = 0;
    // Every file under `dir` in `t`: a subtree present on one side only.
    const auto all_files = [&](const MerkleTree& t, std::string_view dir) {
        for (const Entry& e : t.entries_) {
            if (!is_dir(e.path) && std::string_view(e.path).starts_with(dir)) {
                changed.insert(e.path);
            }
        }
    };
    std::vector<std::string> stack{""};
    while (!stack.empty()) {
        const std::string dir = std::move(stack.back());
        stack.pop_back();
        const Entry* ea = a.find(dir);
        const Entry* eb = b.find(dir);
        if (ea != nullptr && eb != nullptr && ea->hash == eb->hash) {
            continue;
        }
        ++compared;
        if (ea == nullptr || eb == nullptr) {
            all_files(ea != nullptr ? a : b, dir);
            continue;
        }
        std::set<std::string_view> names;
        for (const auto c : a.children(dir)) {
            names.insert(c);
        }
        for (const auto c : b.children(dir)) {
            names.insert(c);
        }
        for (const std::string_view child : names) {
            if (is_dir(child)) {
                stack.emplace_back(child);
                continue;
            }
            const Entry* ca = a.find(child);
            const Entry* cb = b.find(child);
            if (ca == nullptr || cb == nullptr || ca->hash != cb->hash) {
                changed.emplace(child);
            }
        }
    }
    return {std::vector<std::string>(changed.begin(), changed.end()), compared};
}

} // namespace ulsp::cache
