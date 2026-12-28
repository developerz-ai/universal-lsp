#include "file_set.hpp"

#include "engine/core/error.hpp"
#include "imports.hpp"
#include "paths.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

void erase_id(StringMap<std::vector<FileId>>& map, std::string_view key, FileId id) {
    if (const auto it = map.find(key); it != map.end()) {
        std::erase(it->second, id);
        if (it->second.empty()) {
            map.erase(it);
        }
    }
}

std::span<const FileId> lookup(const StringMap<std::vector<FileId>>& map, std::string_view key) {
    const auto it = map.find(key);
    return it == map.end() ? std::span<const FileId>{} : std::span<const FileId>(it->second);
}

} // namespace

void FileSet::expect(std::size_t files) {
    paths_.reserve(files);
    live_.reserve(files);
    ids_.reserve(files);
}

FileId FileSet::add(std::string_view path) {
    if (const auto it = ids_.find(path); it != ids_.end()) {
        return it->second;
    }
    const auto id = static_cast<FileId>(paths_.size());
    paths_.emplace_back(path);
    live_.push_back(true);
    ids_.emplace(std::string(path), id);
    dirs_[std::string(paths::dirname(path))].push_back(id);
    bases_[std::string(paths::basename(path))].push_back(id);
    index_modules(id);
    if (is_swift_manifest(path)) {
        const auto dir = paths::dirname(path);
        move_modules(dir, [&] { packages_.emplace(std::string(dir), id); });
    }
    return id;
}

void FileSet::remove(FileId id) {
    if (!live(id)) {
        throw core::InvariantError("resolve::FileSet::remove",
                                   "file id " + std::to_string(id) + " is not live",
                                   "remove a file once, by the id find() returned");
    }
    const std::string_view p = paths_[id];
    erase_id(dirs_, paths::dirname(p), id);
    erase_id(bases_, paths::basename(p), id);
    if (is_swift_manifest(p)) {
        const auto dir = paths::dirname(p);
        declare(dir, {});
        move_modules(dir, [&] { packages_.erase(packages_.find(dir)); });
    }
    drop_modules(id);
    ids_.erase(ids_.find(p));
    live_[id] = false;
}

void FileSet::index_modules(FileId id) {
    for (const auto name : swift_modules(paths_[id], *this)) {
        modules_[std::string(name)].push_back(id);
    }
}

void FileSet::drop_modules(FileId id) {
    for (const auto name : swift_modules(paths_[id], *this)) {
        erase_id(modules_, name, id);
    }
}

template <class Change>
void FileSet::move_modules(std::string_view dir, const Change& change) {
    std::vector<FileId> below;
    for (FileId id = 0; !declared_.empty() && id < end(); ++id) {
        if (live(id) && paths_[id].ends_with(".swift") && paths::within(paths_[id], dir)) {
            below.push_back(id);
            drop_modules(id);
        }
    }
    change();
    homes_.clear();
    for (const auto id : below) {
        index_modules(id);
    }
}

bool FileSet::declare(std::string_view dir, std::vector<SwiftTarget> targets) {
    const auto it = declared_.find(dir);
    if (it == declared_.end() ? targets.empty() : it->second == targets) {
        return false;
    }
    const auto now = declared_.try_emplace(std::string(dir)).first;
    move_modules(dir, [&] { now->second = std::move(targets); });
    if (now->second.empty()) {
        declared_.erase(now);
    }
    return true;
}

bool SwiftTarget::has(std::string_view file) const {
    const auto of = [&](const std::string& part) {
        return file == part || paths::within(file, part);
    };
    return std::ranges::none_of(without, of) && (!only || std::ranges::any_of(*only, of));
}

/// `path` from `dir`, which it is within.
static std::string_view below(std::string_view path, std::string_view dir) {
    return dir.empty() ? path : path.substr(dir.size() + 1);
}

std::span<const SwiftTarget> FileSet::targets_around(std::string_view path) const {
    if (declared_.empty() || !path.ends_with(".swift") || is_swift_manifest(path)) {
        return {};
    }
    auto dir = paths::dirname(path);
    while (!swift_package(dir)) {
        if (dir.empty()) {
            return {};
        }
        dir = paths::dirname(dir);
    }
    const auto it = declared_.find(dir);
    return it == declared_.end() ? std::span<const SwiftTarget>{} : it->second;
}

std::vector<const SwiftTarget*> FileSet::declared(std::string_view path) const {
    std::vector<const SwiftTarget*> out;
    for (const auto& target : targets_around(path)) {
        if (!target.placed || !paths::within(path, target.dir) ||
            !target.has(below(path, target.dir)) ||
            (!out.empty() && out.front()->dir.size() > target.dir.size())) {
            continue;
        }
        if (!out.empty() && out.front()->dir.size() < target.dir.size()) {
            out.clear();
        }
        out.push_back(&target);
    }
    return out;
}

bool FileSet::left_out(std::string_view path, std::string_view root) const {
    bool out = false;
    for (const auto& target : targets_around(path)) {
        const bool named = target.name == paths::basename(root);
        if (!target.placed && named) {
            return !target.has(below(path, root));
        }
        // It has its files elsewhere, or is one of the directory and has not this file.
        out = out || (target.placed && (named || target.dir == root));
    }
    return out;
}

const SwiftHome& FileSet::swift_home(FileId file) {
    const auto where = path(file);
    homes_.resize(paths_.size());
    auto& home = homes_[file];
    if (home == nullptr) {
        home = std::make_unique<const SwiftHome>(swift_home_of(where, *this));
    }
    return *home;
}

std::optional<FileId> FileSet::find(std::string_view path) const {
    if (const auto it = ids_.find(path); it != ids_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::string_view FileSet::path(FileId id) const {
    if (id >= paths_.size()) {
        throw core::InvariantError("resolve::FileSet::path",
                                   "file id " + std::to_string(id) + " was never issued",
                                   "file ids come from FileSet::add");
    }
    return paths_[id];
}

std::span<const FileId> FileSet::in_dir(std::string_view dir) const {
    return lookup(dirs_, dir);
}

std::span<const FileId> FileSet::in_module(std::string_view module) const {
    return lookup(modules_, module);
}

std::span<const FileId> FileSet::by_basename(std::string_view base) const {
    return lookup(bases_, base);
}

} // namespace ulsp::analysis::resolve
