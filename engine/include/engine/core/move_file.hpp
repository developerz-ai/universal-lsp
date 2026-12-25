// The one rename of a file somebody else may have open (scripts/lint/file-moves.ts).
#ifndef ULSP_ENGINE_CORE_MOVE_FILE_HPP
#define ULSP_ENGINE_CORE_MOVE_FILE_HPP

#include <filesystem>
#include <functional>
#include <system_error>

namespace ulsp::core {

/// What `attempt` says of a file. Windows refuses to rename or replace one while a reader, or a
/// virus scanner, has it open, so there it is tried again for a second. `blocked` is called
/// before each wait.
[[nodiscard]] std::error_code when_free(const std::function<std::error_code()>& attempt,
                                        const std::function<void()>& blocked = {});

/// `from` becomes `to`, over the file that is there: when_free.
[[nodiscard]] std::error_code move_file(const std::filesystem::path& from,
                                        const std::filesystem::path& to,
                                        const std::function<void()>& blocked = {});

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_MOVE_FILE_HPP
