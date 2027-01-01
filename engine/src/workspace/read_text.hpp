// Text files the workspace reads whole. Absence is an answer (nullopt); any
// other failure is not.
#ifndef ULSP_ENGINE_WORKSPACE_READ_TEXT_HPP
#define ULSP_ENGINE_WORKSPACE_READ_TEXT_HPP

#include "engine/core/beneath.hpp"
#include "engine/core/error.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/workspace/defaults.hpp"

#include <filesystem>
#include <memory_resource>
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

/// What `file` holds. Throws `IoError` where it could not be opened or read, or was too large.
inline std::string text_of(const core::Result<core::MappedFile>& file) {
    if (!file) {
        throw core::IoError("workspace::read_text", file.error().problem(), file.error().fix());
    }
    return std::string(file.value().view());
}

/// nullopt when `path` does not exist; its contents otherwise. A file that
/// exists but cannot be read throws an `IoError`.
inline std::optional<std::string> read_text_if_exists(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return std::nullopt;
    }
    return text_of(core::MappedFile::open(path));
}

/// The same for a file that steers the engine (`ulsp.toml`, `ulsp.lock`, ignore files, git's
/// configuration): over the index's own size limit it is refused before it is read, whatever put
/// it there.
inline std::optional<std::string> read_config_if_exists(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return std::nullopt;
    }
    return text_of(core::MappedFile::open(path, std::pmr::new_delete_resource(), max_index_bytes));
}

/// A file at `relative` to `root` that a repository holds, through no link, and no larger than one
/// of the index. It is opened once, below the root, and what it is and how large is asked of what
/// was opened: whatever takes its place between a look at the path and that is refused, and not
/// read.
inline core::Result<core::MappedFile> open_within_limit(const std::filesystem::path& root,
                                                        const std::filesystem::path& relative) {
    return core::MappedFile::open_beneath(root, relative, std::pmr::new_delete_resource(),
                                          max_index_bytes);
}

/// A file at `relative` to `root` that git reads its rules from (`.gitignore`, `.gitattributes`):
/// none in a link, a directory or a pipe of that name, as git has it.
inline std::optional<std::string> read_git_rules(const std::filesystem::path& root,
                                                 const std::filesystem::path& relative) {
    const auto has_rules = [&] {
        std::error_code ec;
        return std::filesystem::is_regular_file(
            std::filesystem::symlink_status(root / relative, ec));
    };
    if (!has_rules()) {
        return std::nullopt; // most directories have none: no more than this look
    }
    const auto file = open_within_limit(root, relative);
    if (!file && (!has_rules() || !core::stays_beneath(root, relative))) {
        return std::nullopt;
    }
    return text_of(file);
}

/// The same for ulsp's own files at `relative` to a workspace root, which an error
/// quotes: through a link, a repository would have it quote a file from elsewhere.
inline std::optional<std::string> read_own_config(const std::filesystem::path& root,
                                                  const std::filesystem::path& relative) {
    const auto status = [&] {
        std::error_code ec;
        return std::filesystem::symlink_status(root / relative, ec);
    };
    if (!std::filesystem::exists(status())) {
        return std::nullopt;
    }
    const auto file = open_within_limit(root, relative);
    if (!file && !std::filesystem::exists(status())) {
        return std::nullopt; // since
    }
    if (!file && (std::filesystem::is_symlink(status()) || !core::stays_beneath(root, relative))) {
        throw core::ConfigError("workspace::read_config",
                                "'" + (root / relative).string() + "' is reached through a link",
                                "put the file itself there: a repository's links are not followed");
    }
    return text_of(file);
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
    return text_of(core::MappedFile::open_beneath(root, relative));
}

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_READ_TEXT_HPP
