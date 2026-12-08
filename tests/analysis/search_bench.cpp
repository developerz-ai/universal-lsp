// Search latency at scale: N synthetic symbols (default 1M) with camel and
// snake names drawn from a fixed vocabulary, then exact, fragment and typo
// queries timed one by one. Targets (plan slice 11): exact <= 0.5 ms, fuzzy
// p99 <= 5 ms at 1M symbols. Not a ctest — timing a Debug or sanitizer build
// means nothing. Run from an optimised build:
//   build/release/tests/analysis/analysis_search_bench [symbols]
#include "analysis/index/symbol_table.hpp"
#include "analysis/search/symbol_search.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Clock = std::chrono::steady_clock;

constexpr std::array kWords{
    "parse",   "load",   "config",  "user",     "session", "token",   "cache",    "request",
    "handler", "server", "client",  "build",    "index",   "graph",   "node",     "edge",
    "query",   "result", "error",   "file",     "path",    "stream",  "buffer",   "event",
    "queue",   "worker", "job",     "schedule", "retry",   "invoice", "payment",  "order",
    "account", "email",  "message", "render",   "view",    "model",   "store",    "update",
    "delete",  "create", "find",    "list",     "count",   "merge",   "split",    "trim",
    "encode",  "decode", "hash",    "verify",   "sign",    "route",   "match",    "filter",
    "sort",    "group",  "reduce",  "map",      "fetch",   "commit",  "rollback", "migrate"};

std::string make_name(std::mt19937& rng, std::uint32_t i) {
    std::uniform_int_distribution<std::size_t> word(0, kWords.size() - 1);
    std::uniform_int_distribution<int> parts(2, 4);
    const int n = parts(rng);
    const bool snake = (i % 3) == 0;
    std::string out;
    for (int p = 0; p < n; ++p) {
        std::string w = kWords.at(word(rng));
        if (snake) {
            out += (p == 0 ? "" : "_") + w;
        } else {
            if (p > 0) {
                w[0] = static_cast<char>(w[0] - 'a' + 'A');
            }
            out += w;
        }
    }
    return out + std::to_string(i % 97);
}

extract::FileFacts synthetic_file(std::mt19937& rng, std::uint32_t first, std::uint32_t count,
                                  std::vector<std::string>& names) {
    extract::FileFacts f;
    f.language = "typescript";
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto name = make_name(rng, first + i);
        names.push_back(name);
        const extract::StrRef ref{static_cast<std::uint32_t>(f.strings.size()),
                                  static_cast<std::uint32_t>(name.size())};
        f.strings += name;
        auto& d = f.defs;
        d.kind.push_back(i % 5 == 0 ? extract::DefKind::class_ : extract::DefKind::function);
        d.name.push_back(ref);
        d.qualified_name.push_back(ref);
        d.range.push_back({.bytes = {i * 40, i * 40 + 30},
                           .start_line = i * 3,
                           .start_col = 0,
                           .end_line = i * 3 + 2,
                           .end_col = 0});
        d.name_range.push_back(d.range.back());
        d.signature.push_back({});
        d.doc.push_back({});
        d.visibility.push_back(extract::Visibility::unspecified);
        d.modifiers.push_back(0);
        d.parent.push_back(extract::kNone);
        d.ordinal.push_back(0);
    }
    return f;
}

struct Stats {
    double p50 = 0;
    double p99 = 0;
    double max = 0;
};

Stats summarize(std::vector<double> ms) {
    std::ranges::sort(ms);
    auto at = [&](double q) {
        return ms[std::min(ms.size() - 1,
                           static_cast<std::size_t>(q * static_cast<double>(ms.size())))];
    };
    return {at(0.5), at(0.99), ms.back()};
}

template <class F>
std::vector<double> time_each(const std::vector<std::string>& queries, F&& run) {
    std::vector<double> ms;
    for (const auto& q : queries) {
        const auto t0 = Clock::now();
        run(q);
        ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
    }
    return ms;
}

} // namespace

int main(int argc, char** argv) {
    const std::uint32_t total =
        argc > 1 ? static_cast<std::uint32_t>(std::stoul(argv[1])) : 1000000;
    constexpr std::uint32_t kPerFile = 100;
    std::mt19937 rng(42); // fixed seed: reproducible numbers
    index::SymbolTable table;
    std::vector<std::string> names;
    names.reserve(total);
    const auto t0 = Clock::now();
    for (std::uint32_t first = 0; first < total; first += kPerFile) {
        const auto facts = synthetic_file(rng, first, std::min(kPerFile, total - first), names);
        table.add_file("src/m" + std::to_string(first / 10000) + "/f" + std::to_string(first) +
                           ".ts",
                       facts, "", {});
    }
    const auto t1 = Clock::now();
    const search::SymbolSearch search(table);
    const auto t2 = Clock::now();

    std::vector<std::string> exact;
    std::vector<std::string> fragments;
    std::vector<std::string> typos;
    std::uniform_int_distribution<std::size_t> pick(0, names.size() - 1);
    for (int i = 0; i < 500; ++i) {
        const auto& n = names[pick(rng)];
        exact.push_back(n);
        fragments.push_back(
            n.substr(0, std::min<std::size_t>(n.size(), static_cast<std::size_t>(4 + (i % 6)))));
        std::string t = n;
        if (t.size() > 6) {
            std::swap(t[3], t[4]); // transposition typo
        }
        typos.push_back(t);
    }
    std::size_t sink = 0;
    const auto exact_lookup =
        summarize(time_each(exact, [&](const std::string& q) { sink += search.exact(q).size(); }));
    const auto exact_search =
        summarize(time_each(exact, [&](const std::string& q) { sink += search.search(q).size(); }));
    const auto fragment = summarize(
        time_each(fragments, [&](const std::string& q) { sink += search.search(q).size(); }));
    const auto typo =
        summarize(time_each(typos, [&](const std::string& q) { sink += search.search(q).size(); }));
    std::printf("symbols %u  table %.0f ms  index build %.0f ms  (checksum %zu)\n", total,
                std::chrono::duration<double, std::milli>(t1 - t0).count(),
                std::chrono::duration<double, std::milli>(t2 - t1).count(), sink);
    std::printf("%-22s %8s %8s %8s\n", "query (500 each)", "p50 ms", "p99 ms", "max ms");
    std::printf("%-22s %8.3f %8.3f %8.3f\n", "exact lookup", exact_lookup.p50, exact_lookup.p99,
                exact_lookup.max);
    std::printf("%-22s %8.3f %8.3f %8.3f\n", "exact name, ranked", exact_search.p50,
                exact_search.p99, exact_search.max);
    std::printf("%-22s %8.3f %8.3f %8.3f\n", "fuzzy fragment", fragment.p50, fragment.p99,
                fragment.max);
    std::printf("%-22s %8.3f %8.3f %8.3f\n", "fuzzy typo", typo.p50, typo.p99, typo.max);
    return 0;
}
