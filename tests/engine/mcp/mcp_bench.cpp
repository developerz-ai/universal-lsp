// Tool latency, end to end through the tool handlers (argument parsing,
// query, rendering, budget), on a real index — plan 101 slice 13's done
// line: relations / impact at depth 5 p99 ≤ 50 ms, explore p99 ≤ 300 ms.
// Not a ctest: timing in a debug or sanitizer build means nothing.
//
//   ulsp init <root> && engine_mcp_bench <root> [samples]
#include "engine/cache/location.hpp"
#include "engine/index/queries.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/watch/null_watcher.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
namespace mcp = ulsp::mcp;

double ms(Clock::duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
}

struct Tool {
    const mcp::ToolRegistry::Entry* entry;
    std::vector<double> times;
    std::size_t errors = 0;
};

void call(Tool& tool, const std::string& arguments) {
    const auto doc = ulsp::rpc::JsonDoc::parse(R"({"arguments":)" + arguments + "}");
    const ulsp::rpc::Sink sink = [](std::string) {};
    ulsp::rpc::RequestContext ctx(ulsp::rpc::Protocol::mcp, std::int64_t{1}, doc.root(), {}, sink);
    const auto start = Clock::now();
    const auto result = tool.entry->spec.handler(doc.root().field("arguments"), ctx);
    tool.times.push_back(ms(Clock::now() - start));
    tool.errors += result.is_error ? 1 : 0;
}

void report(const std::string& name, Tool& tool) {
    auto& t = tool.times;
    std::sort(t.begin(), t.end());
    const auto at = [&](double q) {
        return t[std::min(t.size() - 1,
                          static_cast<std::size_t>(q * static_cast<double>(t.size())))];
    };
    std::printf("%-22s n=%zu p50=%.2f ms p99=%.2f ms max=%.2f ms errors=%zu\n", name.c_str(),
                t.size(), at(0.5), at(0.99), t.back(), tool.errors);
}

} // namespace

int main(int argc, char** argv) {
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    if (args.size() < 2) {
        std::cerr << "usage: engine_mcp_bench <root> [samples]\n";
        return 2;
    }
    const std::size_t samples = args.size() > 2 ? std::stoul(args[2]) : 200;
    const ulsp::core::SystemClock clock;
    mcp::CodeToolsOptions options;
    options.host.root = args[1];
    options.host.cache_env = ulsp::cache::cache_env_from_environment();
    options.host.watcher = [](const std::filesystem::path&) {
        return std::make_unique<ulsp::watch::NullWatcher>();
    };
    auto host_options = options.host;
    host_options.clock = &clock;
    mcp::IndexHost probe(std::move(host_options));
    const auto snap = probe.snapshot(std::chrono::minutes{2});
    const auto registry = mcp::code_tools(clock, std::move(options));

    // Symbols that have dependents, spread evenly over the table.
    std::vector<ulsp::indexer::Row> rows;
    for (ulsp::indexer::Row r = 0; r < snap->symbol_count(); ++r) {
        const auto node = snap->row_node(r);
        if (node != ulsp::indexer::kNoIndex && !snap->graph().in(node).empty()) {
            rows.push_back(r);
        }
    }
    if (rows.empty()) {
        std::cerr << "no symbols with dependents in " << args[1] << "\n";
        return 1;
    }
    const std::size_t stride = std::max<std::size_t>(rows.size() / samples, 1);
    std::printf("index: %zu files, %zu symbols, %zu edges; sampling %zu symbols\n",
                snap->files().size(), snap->symbol_count(), snap->graph().edge_count(),
                std::min(samples, rows.size()));

    Tool relations{registry.find("relations"), {}, 0};
    Tool impact{registry.find("impact"), {}, 0};
    Tool explore{registry.find("explore"), {}, 0};
    Tool warm{registry.find("status"), {}, 0};
    call(warm, "{}"); // waits for the server's own index to load
    for (std::size_t i = 0, n = 0; i < rows.size() && n < samples; i += stride, ++n) {
        const auto handle = ulsp::indexer::symbol_handle(*snap, rows[i]);
        const std::string name(snap->symbols().name(rows[i]));
        call(relations, R"({"handle":")" + handle + R"(","direction":"callers","depth":5})");
        call(impact, R"({"handles":[")" + handle + R"("],"depth":5})");
        const std::string other(snap->symbols().name(rows[(i + rows.size() / 2) % rows.size()]));
        call(explore, R"({"query":)" + ulsp::render::quote(name + " " + other) + "}");
    }
    report("relations depth 5", relations);
    report("impact depth 5", impact);
    report("explore", explore);
    return 0;
}
