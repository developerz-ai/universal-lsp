#include "engine/index/path_scope.hpp"

#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"

#include <algorithm>

namespace ulsp::indexer {
namespace {

#if defined(_WIN32)
/// Whether Windows takes `path` for another name than it is, or for none.
bool names_another(std::string_view path) {
    if (path.size() > 1 && path[1] == ':') {
        path.remove_prefix(2); // the drive
    }
    while (!path.empty()) {
        const auto end = std::min(path.find_first_of("/\\"), path.size());
        const auto name = path.substr(0, end);
        if (name.find_first_of("<>:\"|?*") != std::string_view::npos ||
            (name != "." && name != ".." && (name.ends_with('.') || name.ends_with(' ')))) {
            return true;
        }
        path.remove_prefix(std::min(end + 1, path.size()));
    }
    return false;
}
#endif

/// Why nobody asks for a file as `given`, wherever that is; empty: they may.
std::string_view unusable(std::string_view given) {
    if (core::has_control(given)) {
        return "has a control character in it, which no path of an index has";
    }
#if defined(_WIN32)
    if (names_another(given)) {
        return "has a sign or an end that Windows takes for another name";
    }
#endif
    return {};
}

} // namespace

std::string_view why_not_below(std::string_view given) {
    const auto why = unusable(given);
    return why.empty() ? "lies outside the workspace" : why;
}

std::optional<std::string> path_below(const std::filesystem::path& root, std::string_view given) {
    if (!unusable(given).empty()) {
        return std::nullopt;
    }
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
        if (!path && !unusable(given).empty()) {
            throw PathScopeError("'" + core::visible(given) + "' " + std::string(unusable(given)),
                                 "name a file or a directory as the index does, e.g. src/");
        }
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
