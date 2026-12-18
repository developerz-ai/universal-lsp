// What a log line, a crash file and `ulsp report` may name, as closed lists: the
// one module all three read (docs/engine/crash-reports.md). A value is shareable
// because it is on a list this repository wrote, never because of its shape.
#ifndef ULSP_ENGINE_CORE_ALLOWLIST_HPP
#define ULSP_ENGINE_CORE_ALLOWLIST_HPP

#include <string_view>

namespace ulsp::core::allowlist {

/// `path` (repository-relative, `/`-separated) is a C++ file this build is made
/// of, under engine/, analysis/, daemon/ or cli/. engine/CMakeLists.txt lists them
/// at configure time; tests are not shipped and not on it.
bool source_file(std::string_view path) noexcept;

/// `name` is an LSP or MCP method, or an MCP tool, that ulsp registers.
/// scripts/lint/request-names.ts fails when a registration is missing here.
bool request(std::string_view name) noexcept;

} // namespace ulsp::core::allowlist

#endif // ULSP_ENGINE_CORE_ALLOWLIST_HPP
