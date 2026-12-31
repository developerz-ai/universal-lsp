// `impact` with `list: "tests"`: the test files to run for a change, the list `ulsp affected`
// prints (engine/index/affected.hpp), a page at a time.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_IMPACT_TESTS_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_IMPACT_TESTS_HPP

#include "engine/index/queries.hpp"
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
    /// Where the next page starts; nullopt: this was the last, or the list is no whole one.
    std::optional<std::string> next_cursor;
    /// The deadline passed first: the next answer may have the tests in another order, or fewer,
    /// so there is no going on from here, only the same question from its start.
    bool cut = false;
};

/// `seeds` were changed, `changes` is what the diff says beside them, and `unknown` is what the
/// index does not have. Of a diff that is cut short, or whose `gone` is not whole, the tests are
/// every one, for who breaks by it is not known, and the answer is partial. Those from `offset` on,
/// at most `limit` of them and as many as the answer has room for, after `told`, the lines that say
/// what the change was taken for.
TestsToRun tests_to_run(const ToolEnv& env, std::span<const std::uint32_t> seeds,
                        const indexer::DiffSeeds& changes, const std::vector<std::string>& unknown,
                        const std::string& told, std::size_t offset, std::size_t limit);

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_IMPACT_TESTS_HPP
