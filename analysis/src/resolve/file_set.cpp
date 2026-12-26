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
    for (const auto name : swift_target_names(path)) {
        modules_[std::string(name)].push_back(id);
    }
    if (is_swift_manifest(path)) {
        packages_.emplace(std::string(paths::dirname(path)), id);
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
    for (const auto name : swift_target_names(p)) {
        erase_id(modules_, name, id);
    }
    if (is_swift_manifest(p)) {
        packages_.erase(packages_.find(paths::dirname(p)));
    }
    ids_.erase(ids_.find(p));
    live_[id] = false;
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
