#include "engine/mcp/tools.hpp"
#include "engine/version.h"

#include <chrono>
#include <string>

namespace ulsp::mcp {

ToolSpec status_tool(const core::Clock& clock) {
    const auto started = clock.now();
    return ToolSpec{
        .name = "status",
        .description = "Engine state: version and uptime. Call it to check the server is alive "
                       "and which build answers.",
        .input_schema = R"({"type":"object","properties":{},"additionalProperties":false})",
        .read_only = true,
        .destructive = false,
        .handler =
            [&clock, started](const rpc::JsonValue& /*arguments*/, rpc::RequestContext& /*ctx*/) {
                const auto uptime =
                    std::chrono::duration_cast<std::chrono::seconds>(clock.now() - started);
                return ToolResult{
                    .text = "status: ok\nsummary: ulsp " + std::string(version_string()) + ", up " +
                            std::to_string(uptime.count()) + "s\nversion: " + version_string() +
                            "\nuptime_s: " + std::to_string(uptime.count()) + "\n",
                    .is_error = false,
                };
            },
    };
}

} // namespace ulsp::mcp
