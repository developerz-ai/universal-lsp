// Small text files the workspace reads whole: ignore files, git config,
// `ulsp.toml`. Absence is an answer (nullopt); any other failure is not.
#ifndef ULSP_ENGINE_WORKSPACE_READ_TEXT_HPP
#define ULSP_ENGINE_WORKSPACE_READ_TEXT_HPP

#include "engine/core/mapped_file.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

namespace ulsp::workspace {

/// nullopt when `path` does not exist; its contents otherwise. A file that
/// exists but cannot be read throws the `IoError` from `core::MappedFile`.
inline std::optional<std::string> read_text_if_exists(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return std::nullopt;
    }
    return std::string(core::MappedFile::open(path).value().view());
}

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_READ_TEXT_HPP
