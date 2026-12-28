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

/// Preserve the text reader's throwing I/O contract across the Result boundary.
inline std::string source_text(const core::Result<core::MappedFile>& source) {
    if (!source && source.error().code() == core::ErrorCode::io) {
        const auto& error = source.error();
        throw core::IoError(error.seam(), error.problem(), error.fix(), error.where());
    }
    return std::string(source.value().view());
}

inline bool text_exists(const std::filesystem::path& path, std::filesystem::file_status status,
                        const std::error_code& error) {
    if (error && error != std::errc::no_such_file_or_directory &&
        error != std::errc::not_a_directory) {
        throw core::IoError("workspace::read_text",
                            "cannot stat '" + path.string() + "': " + error.message(),
                            "check that the path is readable");
    }
    return std::filesystem::exists(status);
}

/// nullopt when `path` does not exist; its contents otherwise. A file that
/// exists but cannot be read throws the source reader's error.
inline std::optional<std::string> read_text_if_exists(const std::filesystem::path& path,
                                                      const core::SourceRead& options = {}) {
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (!text_exists(path, status, ec)) {
        return std::nullopt;
    }
    return source_text(core::MappedFile::read_source(path, options));
}

/// The same for a file of the repository that steers the engine (`ulsp.toml`,
/// `ulsp.lock`, ignore files, git's configuration): over the index's own size limit
/// it is refused before it is read, whatever put it there.
inline std::optional<std::string> read_config_if_exists(const std::filesystem::path& path) {
    return read_text_if_exists(path, {.max_bytes = max_index_bytes});
}

/// The same for ulsp's own files at `relative` to a workspace root, which an error
/// quotes: through a link, a repository would have it quote a file from elsewhere.
inline std::optional<std::string> read_own_config(const std::filesystem::path& root,
                                                  const std::filesystem::path& relative) {
    std::error_code ec;
    const auto path = root / relative;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (!text_exists(path, status, ec)) {
        return std::nullopt;
    }
    if (std::filesystem::is_symlink(status) || !core::stays_beneath(root, relative)) {
        throw core::ConfigError("workspace::read_config",
                                "'" + path.string() + "' is reached through a link",
                                "put the file itself there: a repository's links are not followed");
    }
    const auto source =
        core::MappedFile::read_source_beneath(root, relative, {.max_bytes = max_index_bytes});
    return source_text(source);
}

/// `read_text_if_exists` of a path the index names below `root`: also nullopt when a
/// directory on the way is a link by now, so that it names a file elsewhere.
inline std::optional<std::string> read_text_beneath(const std::filesystem::path& root,
                                                    const std::filesystem::path& relative) {
    std::error_code ec;
    const auto path = root / relative;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (!text_exists(path, status, ec) || !core::stays_beneath(root, relative)) {
        return std::nullopt;
    }
    return source_text(core::MappedFile::read_source_beneath(root, relative));
}

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_READ_TEXT_HPP
