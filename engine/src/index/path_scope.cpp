#include "engine/index/path_scope.hpp"

#include "engine/core/path_encoding.hpp"

#include <algorithm>

namespace ulsp::indexer {

std::optional<std::string> path_below(const std::filesystem::path& root, std::string_view given) {
    auto path = core::path_from_utf8(given).lexically_normal();
    if (path.has_root_directory() || path.has_root_name()) {
        path = path.lexically_relative(root);
        if (path.empty()) {
            return std::nullopt; // another drive
        }
    }
    if (path.begin() != path.end() && *path.begin() == "..") {
        return std::nullopt;
    }
    std::string out = core::path_to_utf8(path);
    while (out.ends_with('/')) {
        out.pop_back();
    }
    return out == "." ? std::string() : out;
}

bool is_within(std::string_view path, std::string_view scope) {
    return scope.empty() || path == scope || (path.starts_with(scope) && path[scope.size()] == '/');
}

bool has_files(const IndexSnapshot& snap, std::string_view scope) {
    return std::ranges::any_of(snap.files(),
                               [&](const auto& file) { return is_within(file->path, scope); });
}

PathScope::PathScope(const std::filesystem::path& root, const std::vector<std::string>& paths) {
    for (const auto& given : paths) {
        auto path = path_below(root, given);
        if (!path) {
            throw PathScopeError("'" + given + "' is outside the workspace " +
                                     core::path_text(root),
                                 "name a file or a directory of it, e.g. src/");
        }
        paths_.push_back(std::move(*path));
    }
}

bool PathScope::covers(std::string_view path) const {
    return paths_.empty() || std::ranges::any_of(paths_, [&](const std::string& scope) {
               return is_within(path, scope);
           });
}

void PathScope::require_files(const IndexSnapshot& snap) const {
    for (const auto& path : paths_) {
        // The workspace itself is a place to look, however little is in it.
        if (!path.empty() && !has_files(snap, path)) {
            throw PathScopeError("no indexed file is at '" + path + "' in the workspace",
                                 "check the path (`map` with mode file_tree lists the indexed "
                                 "files); one made since the last sync is not indexed yet");
        }
    }
}

} // namespace ulsp::indexer
