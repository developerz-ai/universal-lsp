// The same questions to two builds: what each answers and what that costs. Not a ctest.
//
//   ulsp init <root>
//   engine_mcp_replay <root> <calls> <answers> [passes]
//
// `calls` has one a line, as an MCP client sends it: {"name":"relations","arguments":{...}}. The
// answers go to the file `answers`, each under its call, so that `diff` of two builds' files says
// what a change did to them. A line a call goes to stdout: the milliseconds of the first time and
// of the fastest, the bytes of the answer, the call.
//
// Where the time goes is callgrind's to say, for a machine under load says nothing with a clock:
//
//   valgrind --tool=callgrind --collect-atstart=no --toggle-collect='*replayed_answer*' ...
//
// and with --dump-after='*replayed_answer*' it writes a file for each call.
//
// The clock of the tools stands still, so that no deadline ends an answer there. The limit to a
// file's processor time (parse::TimeLimit) goes on, and callgrind makes a file reach it: counts of
// a run that cut a parse compare with none (docs/gotchas.md). How many it began, and cut:
//
//   awk '/^c?fn=/ { id = $0; sub(/^c?fn=/, "", id); sub(/\).*/, "", id)
//                   if (match($0, /\) /)) name[id] = substr($0, RSTART + 2)
//                   if (/^cfn/) called = id }
//        /^calls=/ { split(substr($0, 7), n, " "); calls[called] += n[1] }
//        END { for (id in calls) { if (name[id] == "ts_parser_parse") begun += calls[id]
//                                  if (name[id] == "ts_tree_delete") ended += calls[id] }
//              print begun + 0, begun - ended }' callgrind.out
#include "analysis/parse/language_registry.hpp"
#include "engine/cache/location.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/watch/null_watcher.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace mcp = ulsp::mcp;

/// What is measured, and a frame of its own for the profiler to know it by.
[[gnu::noinline]] mcp::ToolResult replayed_answer(const mcp::ToolSpec& spec,
                                                  const mcp::ToolArgs& args,
                                                  ulsp::rpc::RequestContext& ctx) {
    return spec.handler(args, ctx);
}

int main(int argc, char** argv) {
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    if (args.size() < 4) {
        std::cerr << "usage: engine_mcp_replay <root> <calls> <answers> [passes]\n";
        return 2;
    }

    // Without a pass or a call both builds would have the same empty answers, and `diff` nothing to
    // say. So each is refused, and before an index is opened.
    std::size_t passes = 1;
    if (args.size() > 4) {
        const std::string_view text(args[4]);
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), passes);
        if (ec != std::errc{} || end != text.data() + text.size() || passes == 0) {
            std::cerr << "passes is '" << text << "', not a whole number above 0\n";
            return 2;
        }
    }

    struct Replayed {
        std::string call;
        std::string text;
        double first = 0;
        double fastest = std::numeric_limits<double>::infinity();
    };

    std::vector<Replayed> calls;
    std::ifstream in(args[2]);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty()) {
            calls.push_back({line, {}});
        }
    }
    if (!in.eof()) {
        std::cerr << args[2] << " cannot be read\n";
        return 2;
    }
    if (calls.empty()) {
        std::cerr << args[2] << " has no call in it\n";
        return 2;
    }

    const ulsp::core::SystemClock clock;
    const ulsp::core::FakeClock standing;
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
    if (const auto settled = session.workspace("").settle({}, std::chrono::minutes{10});
        !settled.snapshot || settled.timed_out) {
        std::cerr << "the index for " << args[1] << " was not whole within 10 minutes\n";
        return 1;
    }
    const auto registry = mcp::code_tools(session, standing, {std::chrono::minutes{10}});

    const ulsp::rpc::Sink sink = [](std::string) {};
    for (std::size_t pass = 0; pass < passes; ++pass) {
        for (Replayed& each : calls) {
            const auto doc = ulsp::rpc::JsonDoc::parse(each.call);
            const auto* tool = registry.find(doc.root().field("name").as_string());
            if (tool == nullptr) {
                std::cerr << "no such tool: " << each.call << "\n";
                return 1;
            }
            ulsp::rpc::RequestContext ctx(ulsp::rpc::Protocol::mcp, std::int64_t{1}, doc.root(), {},
                                          sink);
            const mcp::ToolArgs parsed(doc.root().field("arguments"), tool->spec.name,
                                       tool->spec.arguments);
            const auto start = std::chrono::steady_clock::now();
            each.text = replayed_answer(tool->spec, parsed, ctx).text;
            const double took =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count();
            each.first = pass == 0 ? took : each.first;
            each.fastest = std::min(each.fastest, took);
        }
    }
    std::ofstream out(args[3], std::ios::binary);
    for (const Replayed& each : calls) {
        out << "=== " << each.call << "\n" << each.text << "\n";
        std::printf("%.3f\t%.3f\t%zu\t%s\n", each.first, each.fastest, each.text.size(),
                    each.call.c_str());
    }
    return out.flush() ? 0 : 1;
}
