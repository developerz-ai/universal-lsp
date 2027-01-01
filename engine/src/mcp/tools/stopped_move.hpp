// What an earlier call had begun when its process was killed: a `rename` of a path, or any write.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_STOPPED_MOVE_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_STOPPED_MOVE_HPP

#include "mcp/tools/common.hpp"

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace ulsp::mcp::detail {

/// Ends it: its files that were out of their places go, or are put back. The answer, if that is all
/// there is to do or something has to be indexed first; "applied" only where the declarations that
/// go with a script are gone from their old place too. Both paths are workspace-relative.
std::optional<render::Frame> end_stopped_call(const ToolEnv& env, const std::string& from,
                                              const std::string& to);

/// Puts back what any call that writes had out of its place when it was killed in the middle of
/// that (edit::put_back_stopped). The answer of the write `target` of `tool`, if there was
/// something: no plan that was made without these files is whole. It looks into each directory of
/// the index, so it is for a write that is applied and would miss something without them.
std::optional<render::Frame> end_stopped_writes(const ToolEnv& env, const std::string& tool,
                                                const std::string& target);

/// The directories that calls which were stopped have left where a move is asked for. What is in
/// one may be the only copy of a save, so they are named whatever is answered, and first of all
/// where a file of such a call is what stands in the way.
class LeftStagings {
public:
    explicit LeftStagings(const ToolEnv& env) : env_(env) {}

    void add(std::string_view path);
    /// Those beside the entry `path`, and in it if it is a directory.
    void look_beside(std::string_view path);
    /// The refusal of a move of the file `path`, which one of them has out of its place; nullopt:
    /// none has.
    std::optional<render::Frame> refusal_of(std::string_view path) const;
    /// Names them in `f`, but for those that nobody needs. Those are removed if the move is
    /// applied.
    void tell(render::Frame& f) const;

private:
    const ToolEnv& env_;
    std::set<std::filesystem::path> found_;
};

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_STOPPED_MOVE_HPP
