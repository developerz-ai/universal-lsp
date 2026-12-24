// How the `ulsp` binary runs mimalloc, its allocator (cli/CMakeLists.txt; no part of a
// sanitizer build).
#ifndef ULSP_CLI_ALLOCATOR_HPP
#define ULSP_CLI_ALLOCATOR_HPP

namespace ulsp::cli {

/// Before the first thread starts. A MIMALLOC_* environment variable still has its say.
void set_up_allocator();

} // namespace ulsp::cli

#endif // ULSP_CLI_ALLOCATOR_HPP
