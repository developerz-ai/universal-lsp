// Search latency at scale: N synthetic symbols (default 1M) with camel and
// snake names drawn from a fixed vocabulary, then exact, fragment, typo,
// abbreviation and question queries timed one by one. Targets (plan slice
// 11): exact <= 0.5 ms, fuzzy p99 <= 5 ms at 1M symbols. Not a ctest — timing
// a Debug or sanitizer build means nothing. Run from an optimised build:
//   build/perf/tests/analysis/analysis_search_bench [symbols]
//
// The `results` line is a hash per row of every hit (row and score bits) its
// queries returned: two builds that print the same hashes answered identically, so a faster
// algorithm can be told from a different one. The last row times PageRank on
// a synthetic graph of the same size twice, both runs cold: the graph as
// built, then the graph with 1% of its edges moved.
#include "analysis/index/symbol_table.hpp"
#include "analysis/rank/pagerank_job.hpp"
#include "analysis/search/symbol_search.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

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

double ms_since(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

// Heap bytes in use, mmap-backed blocks included: the index's flat arrays are
// past the allocator's mmap threshold (0 where the allocator does not say).
std::size_t heap_in_use() {
#if defined(__GLIBC__)
    const auto info = mallinfo2();
    return info.uordblks + info.hblkhd;
#else
    return 0;
#endif
}

// FNV-1a over the rows and score bits of every hit, in order.
struct ResultHash {
    std::uint64_t value = 0xcbf29ce484222325ULL;

    void mix(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            value = (value ^ ((v >> (8 * i)) & 0xffU)) * 0x100000001b3ULL;
        }
    }

    void add(const std::vector<search::Hit>& hits) {
        mix(hits.size());
        for (const auto& h : hits) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &h.score, sizeof bits);
            mix((std::uint64_t{h.row} << 32U) | bits);
        }
    }
};

// One table row (the three columns bench/index_bench.ts reads) and the hash
// of what the queries returned, for the lines printed under the table.
std::uint64_t row(const char* label, const search::SymbolSearch& search,
                  const std::vector<std::string>& queries) {
    ResultHash hash;
    const auto s =
        summarize(time_each(queries, [&](const std::string& q) { hash.add(search.search(q)); }));
    std::printf("%-22s %8.3f %8.3f %8.3f\n", label, s.p50, s.p99, s.max);
    return hash.value;
}

// A call graph shaped like code: `per_node` out-edges each, most of them to a
// small popular head (helpers everyone calls), the rest anywhere.
struct Edges {
    std::vector<std::uint32_t> from;
    std::vector<std::uint32_t> to;
};

// `e` lists each node's edges together, nodes ascending.
rank::Csr to_csr(Edges e, std::uint32_t n) {
    rank::Csr csr;
    csr.out_offsets.assign(n + 1, 0);
    csr.out_weight.assign(n, 0);
    for (const auto from : e.from) {
        ++csr.out_offsets[from + 1];
        csr.out_weight[from] += 1.0F;
    }
    for (std::uint32_t v = 0; v < n; ++v) {
        csr.out_offsets[v + 1] += csr.out_offsets[v];
        std::sort(e.to.begin() + csr.out_offsets[v], e.to.begin() + csr.out_offsets[v + 1]);
    }
    csr.weights.assign(e.to.size(), 1.0F);
    csr.targets = std::move(e.to);
    return csr;
}

void pagerank_rows(std::uint32_t n) {
    std::mt19937 rng(7);
    std::uniform_int_distribution<std::uint32_t> any(0, n - 1);
    std::uniform_int_distribution<std::uint32_t> head(0, std::max<std::uint32_t>(1, n / 100) - 1);
    auto target = [&](std::uint32_t i) { return i % 3 == 0 ? any(rng) : head(rng); };
    constexpr std::uint32_t kPerNode = 5;
    Edges e;
    for (std::uint32_t u = 0; u < n; ++u) {
        if (u % 10 == 9) {
            continue; // a leaf: calls nothing
        }
        for (std::uint32_t k = 0; k < kPerNode; ++k) {
            e.from.push_back(u);
            e.to.push_back(target(u + k));
        }
    }
    const auto before = to_csr(e, n);
    auto t0 = Clock::now();
    const auto cold = rank::pagerank(before, {});
    const double cold_ms = ms_since(t0);
    for (std::size_t i = 0; i < e.to.size(); i += 100) {
        e.to[i] = any(rng); // 1% of the edges move
    }
    const auto after = to_csr(e, n);
    t0 = Clock::now();
    const auto again = rank::pagerank(after, {});
    const double again_ms = ms_since(t0);
    std::printf("pagerank %u nodes, %zu edges: cold %.1f ms, after 1%% of edges moved %.1f ms "
                "(top score %.3g -> %.3g)\n",
                n, e.to.size(), cold_ms, again_ms, *std::ranges::max_element(cold),
                *std::ranges::max_element(again));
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
    const auto heap0 = heap_in_use();
    const search::SymbolSearch search(table);
    const auto heap1 = heap_in_use();
    const auto t2 = Clock::now();
    const auto saved = search::SymbolSearch::save(table);
    const auto t3 = Clock::now();
    {
        const search::SymbolSearch loaded(table, saved);
        std::printf(
            "search index: %.1f MB heap, %.1f MB saved (build and save %.0f ms, load %.0f ms)\n",
            static_cast<double>(heap1 - heap0) / 1e6, static_cast<double>(saved.size()) / 1e6,
            std::chrono::duration<double, std::milli>(t3 - t2).count(), ms_since(t3));
    }

    std::vector<std::string> exact;
    std::vector<std::string> fragments;
    std::vector<std::string> typos;
    std::vector<std::string> shorts;
    std::vector<std::string> abbreviations;
    std::vector<std::string> questions;
    std::uniform_int_distribution<std::size_t> pick(0, names.size() - 1);
    std::uniform_int_distribution<std::size_t> word(0, kWords.size() - 1);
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
        shorts.push_back(n.substr(0, static_cast<std::size_t>(2 + (i % 2))));
        // Two letters of each of three words: `paCoUs` for parseConfigUser.
        std::string abbreviation;
        for (int p = 0; p < 3; ++p) {
            std::string w = kWords.at(word(rng));
            w.resize(2);
            if (p > 0) {
                w[0] = static_cast<char>(w[0] - 'a' + 'A');
            }
            abbreviation += w;
        }
        abbreviations.push_back(abbreviation);
        questions.push_back(std::string("where do we ") + kWords.at(word(rng)) + " the " +
                            kWords.at(word(rng)) + " " + kWords.at(word(rng)) + "?");
    }
    std::size_t sink = 0;
    const auto exact_lookup =
        summarize(time_each(exact, [&](const std::string& q) { sink += search.exact(q).size(); }));
    std::printf("symbols %u  table %.0f ms  index build %.0f ms  (checksum %zu)\n", total,
                std::chrono::duration<double, std::milli>(t1 - t0).count(),
                std::chrono::duration<double, std::milli>(t2 - t1).count(), sink);
    std::printf("%-22s %8s %8s %8s\n", "query (500 each)", "p50 ms", "p99 ms", "max ms");
    std::printf("%-22s %8.3f %8.3f %8.3f\n", "exact lookup", exact_lookup.p50, exact_lookup.p99,
                exact_lookup.max);
    const std::array hashes{
        row("exact name, ranked", search, exact),   row("fuzzy fragment", search, fragments),
        row("fuzzy typo", search, typos),           row("short prefix", search, shorts),
        row("abbreviation", search, abbreviations), row("question", search, questions)};
    std::printf("results (exact, fragment, typo, short, abbreviation, question):");
    for (const auto h : hashes) {
        std::printf(" %016llx", static_cast<unsigned long long>(h));
    }
    std::printf("\n");
    pagerank_rows(total);
    return 0;
}
