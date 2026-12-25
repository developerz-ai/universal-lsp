// `impact` with `list: "tests"`: the test files to run for a change, the list `ulsp affected`
// prints (engine/index/affected.hpp), a page at a time.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_IMPACT_TESTS_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_IMPACT_TESTS_HPP

#include "engine/mcp/tool_env.hpp"
#include "engine/render/text_frame.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ulsp::mcp {

struct TestsToRun {
    render::Frame frame;
    /// Where the next page starts; nullopt: this was the last.
    std::optional<std::string> next_cursor;
};

/// `seeds` were changed, and `unknown`, which the index does not have. The tests from `offset` on,
/// at most `limit` of them and as many as the answer has room for.
TestsToRun tests_to_run(const ToolEnv& env, std::span<const std::uint32_t> seeds,
                        const std::vector<std::string>& unknown, std::size_t offset,
                        std::size_t limit);

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_IMPACT_TESTS_HPP
