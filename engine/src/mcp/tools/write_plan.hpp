// The write tools' shared commit path (gold-standards mcp-write-safety):
// preview by default, the same diff on apply, refuse an edit that adds parse
// errors (nothing is written then), refuse a file that drifted since
// indexing, write nothing when any file cannot be replaced, and one audit
// line per call.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_WRITE_PLAN_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_WRITE_PLAN_HPP

#include "engine/edit/text_edit.hpp"
#include "engine/mcp/code_tools.hpp"

#include <string>
#include <vector>

namespace ulsp::mcp::detail {

struct FilePlan {
    std::uint32_t file = 0; // index into the snapshot's files
    std::string before;     // the file's current (fresh) text
    std::vector<edit::TextEdit> edits;
};

struct WriteRequest {
    std::string tool;
    /// What the call targets, for the summary and the audit line.
    std::string target;
    std::vector<FilePlan> files;
    bool apply = false;
    /// The same call with `"apply":true`, offered after a preview.
    std::string apply_call;
    /// Test seam (edit::ReplaceFault).
    edit::ReplaceFault fault;
};

/// The file's text when it still holds what the index saw; nullopt (and
/// `frame` refused) when it drifted or vanished.
std::optional<std::string> fresh_text(const ToolEnv& env, std::uint32_t file, render::Frame& frame);

render::Frame commit(const ToolEnv& env, const WriteRequest& request);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_WRITE_PLAN_HPP
