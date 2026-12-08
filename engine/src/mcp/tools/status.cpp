#include "engine/mcp/tools.hpp"
#include "engine/version.h"

#include <chrono>
#include <string>
#include <utility>

namespace ulsp::mcp {

ToolSpec status_tool(const core::Clock& clock, StatusSource index) {
    const auto started = clock.now();
    return ToolSpec{
        .name = "status",
        .description = "Engine and index state: version, uptime, index epoch, files and symbols "
                       "per language, files pending reindex, watcher health, memory. A missing "
                       "or unusable index is an error naming the fix.",
        .input_schema = R"j({"type":"object","properties":{},"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [&clock, started, index = std::move(index)](const rpc::JsonValue& /*arguments*/,
                                                        rpc::RequestContext& /*ctx*/) {
                const auto uptime =
                    std::chrono::duration_cast<std::chrono::seconds>(clock.now() - started);
                const std::string extra = index ? index() : std::string();
                return ToolResult{
                    .text = "status: ok\nsummary: ulsp " + std::string(version_string()) + ", up " +
                            std::to_string(uptime.count()) + "s\nversion: " + version_string() +
                            "\nuptime_s: " + std::to_string(uptime.count()) + "\n" + extra,
                    .is_error = false,
                };
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
