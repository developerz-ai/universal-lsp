// Single-core extraction throughput on a large TypeScript file (the fixture
// repeated): parse alone, tags-only extraction (the target: >= 5 MB/s/core,
// plan 101 slice 09) and extraction with the built-in rules. Prints one line;
// exits non-zero below target in an optimised build.
//
//   build/<preset>/tests/analysis/analysis_extract_bench [megabytes]
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "engine/core/arena.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr double kTargetMbPerSecond = 5.0;

std::string fixture() {
    std::ifstream in(ULSP_ANALYSIS_FIXTURES "/typescript/sample.ts", std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

using namespace ulsp::analysis;

double measure(const parse::Language& language, const std::string& source) {
    constexpr int kRuns = 5;
    double best = 0;
    for (int run = 0; run < kRuns; ++run) {
        const ulsp::core::ArenaScope scope;
        const auto start = std::chrono::steady_clock::now();
        auto facts = extract::extract_file_facts(language, source,
                                                 {.registry = nullptr,
                                                  .stop = {},
                                                  .scratch = scope.resource(),
                                                  .skip = {.max_bytes = source.size(),
                                                           .minified_line_bytes = 1000,
                                                           .minified_average_line = 200}});
        const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
        (void)facts.value();
        best = std::max(best,
                        static_cast<double>(source.size()) / (1024.0 * 1024.0) / elapsed.count());
    }
    return best;
}

double measure_parse(const parse::Language& language, const std::string& source) {
    double best = 0;
    for (int run = 0; run < 5; ++run) {
        const auto start = std::chrono::steady_clock::now();
        auto tree = parse::parse({.language = language.ts_language(),
                                  .bytes = source,
                                  .old_tree = nullptr,
                                  .included_ranges = {}},
                                 {});
        const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
        (void)tree.value();
        best = std::max(best,
                        static_cast<double>(source.size()) / (1024.0 * 1024.0) / elapsed.count());
    }
    return best;
}

} // namespace

int main(int argc, char** argv) {
    const double megabytes = argc > 1 ? std::strtod(argv[1], nullptr) : 0.9;
    const auto unit = fixture();
    if (unit.empty()) {
        std::fprintf(stderr, "fixture not found under %s\n", ULSP_ANALYSIS_FIXTURES);
        return 2;
    }
    std::string source;
    while (static_cast<double>(source.size()) < megabytes * 1024 * 1024) {
        source += unit;
    }
    const auto& full = *parse::LanguageRegistry::builtin().find("typescript");
    // Tags-only: the grammar's tags.scm and nothing from the language's rules.
    auto spec = full.spec();
    spec.rules = {};
    std::vector<parse::LanguageSpec> specs;
    specs.push_back(std::move(spec));
    const parse::LanguageRegistry tags_registry(std::move(specs));
    const auto& tags_only = *tags_registry.find("typescript");
    (void)full.queries(); // compile queries outside the timed region
    (void)tags_only.queries();

    const double mib = static_cast<double>(source.size()) / (1024.0 * 1024.0);
    const double parse_only = measure_parse(full, source);
    const double tags = measure(tags_only, source);
    const double with_rules = measure(full, source);
    std::printf("typescript %.2f MiB, best of 5, MB/s/core: parse %.2f | tags-only extraction %.2f "
                "(target %.1f) | "
                "with built-in rules %.2f\n",
                mib, parse_only, tags, kTargetMbPerSecond, with_rules);
#if defined(NDEBUG)
    return tags >= kTargetMbPerSecond ? 0 : 1;
#else
    return 0; // unoptimised: report only
#endif
}
