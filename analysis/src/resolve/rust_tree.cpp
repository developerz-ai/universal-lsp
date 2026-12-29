#include "rust_tree.hpp"

#include "paths.hpp"

#include <algorithm>
#include <string>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::FileFacts;
using extract::kNone;

namespace {

/// Modules in one another, and folders: nobody nests so many.
constexpr int most = 64;

bool root_name(std::string_view base) {
    return base == "lib.rs" || base == "main.rs";
}

} // namespace

bool rust_out_of_line(const FileFacts& facts, std::uint32_t def) {
    return facts.defs.kind[def] == DefKind::module &&
           facts.defs.signature[def].end == facts.defs.range[def].bytes.end;
}

std::optional<FileId> RustTree::at(std::string_view dir, std::string_view base) {
    const auto path = paths::join(dir, base);
    return path ? files_.file(*path) : std::nullopt;
}

bool RustTree::is_root(FileId file) const {
    const auto path = files_.path(file);
    return files_.crates().packaged(path) ? files_.crates().is_root(file)
                                          : root_name(paths::basename(path));
}

/// The files whose modules lie in `dir`.
std::vector<FileId> RustTree::owners_in(std::string_view dir) {
    auto out = files_.crates().roots_in(dir);
    for (const std::string_view base : {"mod.rs", "lib.rs", "main.rs"}) {
        const auto file = at(dir, base);
        if (file && std::ranges::find(out, *file) == out.end()) {
            out.push_back(*file);
        }
    }
    if (const auto file = dir.empty() ? std::nullopt : files_.file(std::string(dir) + ".rs")) {
        out.push_back(*file);
    }
    return out;
}

const std::vector<FileId>& RustTree::roots(FileId file) {
    const auto [known, fresh] = roots_.try_emplace(file);
    if (!fresh) {
        return known->second;
    }
    // Up from `mod` to `mod`, and not by the folders: lib.rs and main.rs lie in one.
    std::set<FileId> out;
    std::set<RustItem> seen{{file, kNone}};
    for (auto next = seen; !next.empty() && seen.size() < most;) {
        std::set<RustItem> up;
        for (const auto [each, def] : next) {
            if (is_root(each)) {
                out.insert(each);
                continue;
            }
            for (const auto parent : parents_of(each)) {
                if (seen.insert({parent.first, kNone}).second) {
                    up.emplace(parent.first, kNone);
                }
            }
        }
        next = std::move(up);
    }
    return known->second = {out.begin(), out.end()};
}

std::set<RustItem> RustTree::above(const std::set<RustItem>& modules) {
    std::set<RustItem> out;
    for (const auto [file, def] : modules) {
        const auto* const facts = files_.facts(file);
        if (def == kNone) {
            const auto& parents = parents_of(file);
            out.insert(parents.begin(), parents.end());
        } else if (facts != nullptr) {
            auto up = facts->defs.parent[def];
            while (up != kNone && facts->defs.kind[up] != DefKind::module) {
                up = facts->defs.parent[up];
            }
            out.emplace(file, up);
        }
    }
    return out;
}

bool RustTree::inside(RustItem module, RustItem around) {
    std::set<RustItem> at{module};
    for (int i = 0; i < most && !at.empty(); ++i) {
        if (at.contains(around)) {
            return true;
        }
        at = above(at);
    }
    return false;
}

/// The modules of file `by` that have a `mod till;` for `file`.
std::set<RustItem> RustTree::declaring(FileId file, FileId by) {
    std::set<RustItem> out;
    const auto* const facts = by == file ? nullptr : files_.facts(by);
    for (std::uint32_t d = 0; facts != nullptr && d < facts->defs.size(); ++d) {
        if (rust_out_of_line(*facts, d) && files_of(by, d).contains({file, kNone})) {
            out.emplace(by, facts->defs.parent[d]);
        }
    }
    return out;
}

/// The modules that a `mod till;` for the file is in.
const std::set<RustItem>& RustTree::parents_of(FileId file) {
    const auto [known, fresh] = parents_.try_emplace(file);
    if (!fresh || is_root(file)) {
        return known->second;
    }
    auto& out = known->second;
    const auto path = files_.path(file);
    const auto here = paths::dirname(path);
    auto dir = paths::basename(path) == "mod.rs" ? paths::dirname(here) : here;
    for (int i = 0; i < most && out.empty(); ++i) { // `mod a { mod till; }` is in a/till.rs
        for (const auto owner : owners_in(dir)) {
            out.merge(declaring(file, owner));
        }
        if (dir.empty()) {
            break;
        }
        dir = paths::dirname(dir);
    }
    if (out.empty()) { // `#[path = "till_tests.rs"] mod tests;`
        for (const auto beside : files_.crates().sources_in(here)) {
            out.merge(declaring(file, beside));
        }
    }
    return out;
}

std::set<RustItem> RustTree::files_of(FileId file, std::uint32_t def) {
    const FileFacts& facts = *files_.facts(file);
    const auto path = files_.path(file);
    const auto here = paths::dirname(path);
    std::set<RustItem> out;
    const auto add = [&](std::string_view dir, std::string_view relative) {
        if (const auto found = at(dir, relative)) {
            out.emplace(*found, kNone);
        }
    };
    if ((facts.defs.modifiers[def] & extract::modifier::relocated) != 0) {
        if (facts.defs.parent[def] == kNone) { // else it is beside the folder of its module
            add(here, facts.receiver_of(def));
        }
        return out;
    }
    std::string below(facts.str(facts.defs.qualified_name[def])); // `a::till`
    for (auto cut = below.find("::"); cut != std::string::npos; cut = below.find("::")) {
        below.replace(cut, 2, "/");
    }
    const auto dir =
        is_root(file) || paths::basename(path) == "mod.rs" ? here : paths::without_extension(path);
    add(dir, below + ".rs");
    add(dir, below + "/mod.rs");
    return out;
}

const std::vector<std::uint32_t>& RustTree::modules_of(FileId file) {
    const auto [known, fresh] = around_.try_emplace(file);
    const auto* const facts = fresh ? files_.facts(file) : nullptr;
    if (facts == nullptr) {
        return known->second;
    }
    const auto& defs = facts->defs;
    std::vector<std::uint32_t> open; // both tables are in document order
    std::uint32_t next = 0;
    for (const auto& range : facts->imports.range) {
        const auto at = range.bytes.begin;
        for (; next < defs.size() && defs.range[next].bytes.begin <= at; ++next) {
            if (defs.kind[next] == DefKind::module) {
                open.push_back(next);
            }
        }
        while (!open.empty() && defs.range[open.back()].bytes.end <= at) {
            open.pop_back();
        }
        known->second.push_back(open.empty() ? kNone : open.back());
    }
    return known->second;
}

} // namespace ulsp::analysis::resolve
