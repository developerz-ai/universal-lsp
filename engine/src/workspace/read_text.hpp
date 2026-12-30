// Text files the workspace reads whole. Absence is an answer (nullopt); any
// other failure is not.
#ifndef ULSP_ENGINE_WORKSPACE_READ_TEXT_HPP
#define ULSP_ENGINE_WORKSPACE_READ_TEXT_HPP

#include "engine/core/beneath.hpp"
#include "engine/core/error.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/workspace/defaults.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

namespace ulsp::workspace {

/// Whether the index would leave `path` out for its size: whoever reads a file of a workspace for a
/// request asks first, for what is in a clone may be of any.
inline bool over_index_limit(const std::filesystem::path& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    return !ec && size > max_index_bytes;
}

/// nullopt when `path` does not exist; its contents otherwise. A file that
/// exists but cannot be read throws the `IoError` from `core::MappedFile`.
inline std::optional<std::string> read_text_if_exists(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return std::nullopt;
    }
    return std::string(core::MappedFile::open(path).value().view());
}

/// The same for a file of the repository that steers the engine (`ulsp.toml`,
/// `ulsp.lock`, ignore files, git's configuration): over the index's own size limit
/// it is refused before it is read, whatever put it there.
inline std::optional<std::string> read_config_if_exists(const std::filesystem::path& path) {
    std::error_code ec;
    if (const auto size = std::filesystem::file_size(path, ec); !ec && size > max_index_bytes) {
        throw core::IoError("workspace::read_config",
                            "'" + path.string() + "' is " + std::to_string(size) +
                                " bytes, over the limit of " + std::to_string(max_index_bytes),
                            "make it smaller; a configuration file is written by hand");
    }
    return read_text_if_exists(path);
}

/// The same for a file at `relative` to `root` that git reads its rules from (`.gitignore`,
/// `.gitattributes`): none in a link, a directory or a pipe of that name, as git has it.
inline std::optional<std::string> read_git_rules(const std::filesystem::path& root,
                                                 const std::filesystem::path& relative) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(root / relative, ec);
    if (!std::filesystem::is_regular_file(status) || !core::stays_beneath(root, relative)) {
        return std::nullopt;
    }
    return read_config_if_exists(root / relative);
}

/// The same for ulsp's own files at `relative` to a workspace root, which an error
/// quotes: through a link, a repository would have it quote a file from elsewhere.
inline std::optional<std::string> read_own_config(const std::filesystem::path& root,
                                                  const std::filesystem::path& relative) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(root / relative, ec);
    if (!std::filesystem::exists(status)) {
        return std::nullopt;
    }
    if (std::filesystem::is_symlink(status) || !core::stays_beneath(root, relative)) {
        throw core::ConfigError("workspace::read_config",
                                "'" + (root / relative).string() + "' is reached through a link",
                                "put the file itself there: a repository's links are not followed");
    }
    return read_config_if_exists(root / relative);
}

/// `read_text_if_exists` of a path the index names below `root`: also nullopt when a
/// directory on the way is a link by now, so that it names a file elsewhere.
inline std::optional<std::string> read_text_beneath(const std::filesystem::path& root,
                                                    const std::filesystem::path& relative) {
    std::error_code ec;
    if (!core::stays_beneath(root, relative) ||
        !std::filesystem::exists(std::filesystem::symlink_status(root / relative, ec))) {
        return std::nullopt;
    }
    return std::string(core::MappedFile::open_beneath(root, relative).value().view());
}

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_READ_TEXT_HPP
