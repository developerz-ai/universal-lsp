// The files that go when a path does, read from the disk: what is not indexed goes along too.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_CARRIED_FILES_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_CARRIED_FILES_HPP

#include "engine/edit/move_files.hpp"
#include "engine/edit/move_plan.hpp"
#include "engine/mcp/code_tools.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::mcp::detail {

/// A file that moves. `file`: in the index; kNoIndex: it is not indexed, and goes as it is.
struct Carried {
    std::string from;
    std::uint32_t file = indexer::kNoIndex;
};

struct CarriedFiles {
    /// The one that was asked for, and that of its declarations.
    std::vector<edit::PathMove> moves;
    std::vector<Carried> files;                   // by path
    std::vector<edit::DirectoryMove> directories; // the deepest first
};

/// nullopt: it cannot go, and `f` says why.
std::optional<CarriedFiles> carried_files(const ToolEnv& env, const edit::PathMove& move,
                                          render::Frame& f);

/// `b.ts` of `src/b.ts`.
std::string_view last_name(std::string_view path);
std::filesystem::file_type kind_on_disk(const std::filesystem::path& path);
/// The answer to a move that is not made.
render::Frame move_refused(std::string summary, std::string fix);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_CARRIED_FILES_HPP
