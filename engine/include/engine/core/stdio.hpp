// The process's standard streams carry protocol bytes (LSP/MCP framing,
// Content-Length counts) and `--version`'s bare semver. On Windows the C
// runtime opens them in text mode: "\n" is written as "\r\n" and a lone 0x1A
// ends input, which corrupts every framed message. Each entrypoint calls this
// first, before anything reads or writes a standard stream
// (scripts/lint/binary-stdio.ts). Elsewhere it does nothing.
#ifndef ULSP_ENGINE_CORE_STDIO_HPP
#define ULSP_ENGINE_CORE_STDIO_HPP

namespace ulsp::core {

/// Puts stdin, stdout and stderr in binary mode. Throws `IoError` naming the
/// stream when the runtime refuses.
void use_binary_stdio();

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_STDIO_HPP
