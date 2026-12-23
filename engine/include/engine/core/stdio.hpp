// The process's standard streams carry protocol bytes (LSP/MCP framing,
// Content-Length counts) and `--version`'s bare semver. On Windows the C
// runtime opens them in text mode: "\n" is written as "\r\n" and a lone 0x1A
// ends input, which corrupts every framed message. Each entrypoint calls this
// first, before anything reads or writes a standard stream
// (scripts/lint/binary-stdio.ts). Elsewhere it does nothing.
#ifndef ULSP_ENGINE_CORE_STDIO_HPP
#define ULSP_ENGINE_CORE_STDIO_HPP

#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>

namespace ulsp::core {

/// Reads all bytes, preserving an empty stream and reporting an I/O failure as nullopt.
std::optional<std::string> read_stream(std::istream& in);

/// Reads a whole file, of any kind (a pipe is one). Nullopt when it cannot be
/// opened or a read fails, as a directory's does.
std::optional<std::string> read_file(const std::filesystem::path& file);

/// Puts stdin, stdout and stderr in binary mode. Throws `IoError` naming the
/// stream when the runtime refuses.
void use_binary_stdio();

/// Whether a person may be reading stderr.
bool stderr_is_terminal() noexcept;

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_STDIO_HPP
