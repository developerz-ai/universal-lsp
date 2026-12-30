// Tool latency, end to end through the tool handlers (argument parsing,
// query, rendering, budget), on a real index — plan 101 slice 13's done
// line: relations / impact at depth 5 p99 ≤ 50 ms, explore p99 ≤ 300 ms.
// Not a ctest: timing in a debug or sanitizer build means nothing.
//
// Every call is timed in kPasses passes over the whole sample and keeps its
// fastest time. On a shared runner a preempted or page-faulting call only ever
// adds time, and a p99 of 200 samples is their second slowest: two such calls
// took relations from 0.06 to 1.69 ms on one commit (#348). A slower query is
// slower in every pass, so the minimum keeps a real regression and drops that
// noise; the passes are seconds apart, so one stall cannot reach all of them.
// The slowest call is printed: which symbol it is says whether a change is the query's.
// That gated p99 is best-of-5 replay latency. The first pass's p99 is printed
// beside it, not gated: a cold first call is what warm_search_ms gates, and a
// single pass's p99 is exactly the noise above.
//
//   ulsp init <root> && engine_mcp_bench <root> [samples]     five times as many for the walks
#include "analysis/parse/language_registry.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/watch/null_watcher.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
namespace mcp = ulsp::mcp;

double ms(Clock::duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
}

constexpr int kPasses = 5;

struct Tool {
    const mcp::ToolRegistry::Entry* entry;
    std::vector<std::string> calls; // each call's arguments
    std::vector<double> times;      // each call's fastest, in ms
    std::vector<double> first;      // each call's first time, in ms
    std::size_t errors = 0;
};

/// Times every call of `tool` once, keeping each call's fastest time so far.
void pass(Tool& tool) {
    tool.times.resize(tool.calls.size(), std::numeric_limits<double>::infinity());
    const ulsp::rpc::Sink sink = [](std::string) {};
    for (std::size_t i = 0; i < tool.calls.size(); ++i) {
        const auto doc = ulsp::rpc::JsonDoc::parse(R"({"arguments":)" + tool.calls[i] + "}");
        ulsp::rpc::RequestContext ctx(ulsp::rpc::Protocol::mcp, std::int64_t{1}, doc.root(), {},
                                      sink);
        const auto start = Clock::now();
        const mcp::ToolSpec& spec = tool.entry->spec;
        const mcp::ToolArgs args(doc.root().field("arguments"), spec.name, spec.arguments);
        const auto result = spec.handler(args, ctx);
        const double took = ms(Clock::now() - start);
        tool.times[i] = std::min(tool.times[i], took);
        if (tool.first.size() < tool.calls.size()) {
            tool.first.push_back(took);
        }
        tool.errors += result.is_error ? 1 : 0;
    }
}

/// By the hash of path, qualified name, kind and ordinal: the first of them are a sample that an
/// index with more symbols hardly changes. Picked by row, 900 more symbols on django gave 200
/// others, two of them hubs, and the p99 of `impact` went from 0.94 to 2.26 ms; the same symbols
/// asked of both builds took the same time.
void in_order_of_their_keys(const ulsp::indexer::IndexSnapshot& snap,
                            std::vector<ulsp::indexer::Row>& rows) {
    std::vector<std::pair<ulsp::core::Hash128, ulsp::indexer::Row>> keyed;
    keyed.reserve(rows.size());
    for (const auto row : rows) {
        keyed.emplace_back(snap.symbols().key(row).hash(), row);
    }
    std::ranges::sort(keyed, {}, [](const auto& each) {
        return std::tuple(each.first.high, each.first.low, each.second);
    });
    std::ranges::transform(keyed, rows.begin(), [](const auto& each) { return each.second; });
}

/// Quantile `q` of `t`, sorted.
double at(const std::vector<double>& t, double q) {
    return t[std::min(t.size() - 1, static_cast<std::size_t>(q * static_cast<double>(t.size())))];
}

/// The tool's best-of-5 p99, after printing its line.
double report(const std::string& name, Tool& tool) {
    const auto slowest = std::ranges::max_element(tool.times) - tool.times.begin();
    const std::string call = tool.calls[static_cast<std::size_t>(slowest)];
    auto& t = tool.times;
    std::sort(t.begin(), t.end());
    std::sort(tool.first.begin(), tool.first.end());
    std::printf("%-22s n=%zu best-of-%d p50=%.2f ms p99=%.2f ms max=%.2f ms; first pass p99=%.2f "
                "ms; errors=%zu; slowest %s\n",
                name.c_str(), t.size(), kPasses, at(t, 0.5), at(t, 0.99), t.back(),
                at(tool.first, 0.99), tool.errors, call.c_str());
    return at(t, 0.99);
}

} // namespace

int main(int argc, char** argv) {
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    if (args.size() < 2) {
        std::cerr << "usage: engine_mcp_bench <root> [samples]\n";
        return 2;
    }
    std::size_t samples = 200;
    if (args.size() > 2) {
        const std::string_view text(args[2]);
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), samples);
        if (ec != std::errc{} || end != text.data() + text.size() || samples == 0) {
            std::cerr << "samples is '" << text << "', not a whole number above 0\n";
            return 2;
        }
    }
    const ulsp::core::SystemClock clock;
    ulsp::session::RegistryOptions options;
    options.host.registry = &ulsp::analysis::parse::LanguageRegistry::builtin();
    options.host.clock = &clock;
    options.host.cache_env = ulsp::cache::cache_env_from_environment();
    options.host.watcher = [](const std::filesystem::path&) {
        return std::make_unique<ulsp::watch::NullWatcher>();
    };
    ulsp::session::WorkspaceRegistry workspaces(std::move(options));
    const ulsp::session::ProcessInfo process{"runner", 0, clock.now(), &clock};
    ulsp::session::Session session(workspaces, args[1], process);
    const auto settled = session.workspace("").settle({}, std::chrono::minutes{2});
    const auto snap = settled.snapshot;
    if (!snap || settled.timed_out) { // cut short it has a snapshot too, of what was done by then
        std::cerr << "the index for " << args[1] << " was not whole within 2 minutes. Fix: `ulsp "
                  << "init` first, of the same build and with the same XDG_CACHE_HOME\n";
        return 1;
    }
    const auto registry = mcp::code_tools(session, clock);

    // Symbols with proven callers. The others are asked apart: a zero is checked against the
    // text of every file (index/name_uses.hpp).
    std::vector<ulsp::indexer::Row> rows;
    std::vector<ulsp::indexer::Row> uncalled;
    for (ulsp::indexer::Row r = 0; r < snap->symbols().size(); ++r) {
        if (!snap->symbols().live(r)) {
            continue; // tombstoned by an edit since the last compaction
        }
        const auto node = snap->row_node(r);
        if (node != ulsp::indexer::kNoIndex) {
            const bool called = ulsp::indexer::proven_uses(*snap, node).calls != 0;
            (called ? rows : uncalled).push_back(r);
        }
    }
    if (rows.empty()) {
        std::cerr << "no symbols with callers in " << args[1] << ": " << snap->files().size()
                  << " files, " << uncalled.size() << " symbols\n";
        return 1;
    }

    in_order_of_their_keys(*snap, rows);
    in_order_of_their_keys(*snap, uncalled);
    // The two walks take a hundredth of explore's time.
    const std::size_t taken = std::min(samples, rows.size());
    const std::size_t walked = std::min(samples * 5, rows.size());

    std::printf("index: %zu files, %zu symbols, %zu edges; sampling %zu of %zu called symbols, "
                "%zu for the walks\n",
                snap->files().size(), snap->symbol_count(), snap->graph().edge_count(), taken,
                rows.size(), walked);

    Tool relations{registry.find("relations"), {}, {}, {}, 0};
    Tool impact{registry.find("impact"), {}, {}, {}, 0};
    Tool explore{registry.find("explore"), {}, {}, {}, 0};
    Tool zero{registry.find("relations"), {}, {}, {}, 0};
    for (std::size_t n = 0; n < walked; ++n) {
        const auto handle = ulsp::indexer::symbol_handle(*snap, rows[n]);
        relations.calls.push_back(R"({"handle":")" + handle +
                                  R"(","direction":"callers","depth":5})");
        impact.calls.push_back(R"({"handles":[")" + handle + R"("],"depth":5})");
    }
    for (std::size_t n = 0; n < taken; ++n) {
        const std::string name(snap->symbols().name(rows[n]));
        const std::string other(snap->symbols().name(rows[(n + taken) % rows.size()]));
        explore.calls.push_back(R"({"query":)" + ulsp::render::quote(name + " " + other) + "}");
    }
    for (std::size_t n = 0; n < std::min(samples, uncalled.size()); ++n) {
        zero.calls.push_back(R"({"handle":")" + ulsp::indexer::symbol_handle(*snap, uncalled[n]) +
                             R"("})");
    }
    for (int n = 0; n < kPasses; ++n) {
        pass(relations);
        pass(impact);
        pass(explore);
        pass(zero);
    }
    const double relations_p99 = report("relations depth 5", relations);
    const double impact_p99 = report("impact depth 5", impact);
    const double explore_p99 = report("explore", explore);
    const std::size_t errors = relations.errors + impact.errors + explore.errors + zero.errors;
    if (!zero.calls.empty()) {
        report("relations, a zero", zero);
    }
    // One machine-readable line for bench/index_bench.ts (scripts/perf/gate.ts).
    std::printf("json {\"relations_p99_ms\":%.2f,\"impact_p99_ms\":%.2f,\"explore_p99_ms\":%.2f,"
                "\"tool_errors\":%zu}\n",
                relations_p99, impact_p99, explore_p99, errors);
    return 0;
}
