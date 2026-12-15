// Single-core extraction throughput, one row per language: the language's
// fixture repeated to the size asked for, then parse alone, tags-only
// extraction (tags.scm without the facts query; the target: >= 5 MB/s/core,
// plan 101 slice 09) and extraction with the language's rules. CPU time of this thread, best of 5,
// so a busy machine does not move the number. Exits non-zero when a tags-only row is below target
// in an optimised build.
//
//   build/perf/tests/analysis/analysis_extract_bench [megabytes] [language ...]
//   ... --only=parse|tags|rules   one column, for a profiler (callgrind)
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "engine/core/arena.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr double kTargetMbPerSecond = 5.0;
constexpr int kRuns = 5;
constexpr double kMebibyte = 1024.0 * 1024.0;

using namespace ulsp::analysis;

/// `fixtures/<language>/sample.*`, or empty when the language has none.
std::string fixture(std::string_view language) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::path(ULSP_ANALYSIS_FIXTURES) / language;
    if (!fs::is_directory(dir)) {
        return {};
    }
    for (const auto& entry : fs::directory_iterator(dir)) {
        const auto name = entry.path().filename().string();
        if (entry.is_regular_file() && !name.ends_with(".facts.txt")) {
            std::ifstream in(entry.path(), std::ios::binary);
            std::ostringstream out;
            out << in.rdbuf();
            return out.str();
        }
    }
    return {};
}

double megabytes_per_second(std::size_t bytes, std::clock_t ticks) {
    const double seconds = static_cast<double>(ticks) / CLOCKS_PER_SEC;
    return seconds <= 0 ? 0 : static_cast<double>(bytes) / kMebibyte / seconds;
}

double measure(const parse::Language& language, const std::string& source) {
    double best = 0;
    for (int run = 0; run < kRuns; ++run) {
        const ulsp::core::ArenaScope scope;
        const auto start = std::clock();
        auto facts = extract::extract_file_facts(language, source,
                                                 {.registry = nullptr,
                                                  .stop = {},
                                                  .scratch = scope.resource(),
                                                  .skip = {.max_bytes = source.size(),
                                                           .minified_line_bytes = 1000,
                                                           .minified_average_line = 200}});
        const auto ticks = std::clock() - start;
        (void)facts.value();
        best = std::max(best, megabytes_per_second(source.size(), ticks));
    }
    return best;
}

double measure_parse(const parse::Language& language, const std::string& source) {
    double best = 0;
    for (int run = 0; run < kRuns; ++run) {
        const auto start = std::clock();
        auto tree = parse::parse({.language = language.ts_language(),
                                  .bytes = source,
                                  .old_tree = nullptr,
                                  .included_ranges = {}},
                                 {});
        const auto ticks = std::clock() - start;
        (void)tree.value();
        best = std::max(best, megabytes_per_second(source.size(), ticks));
    }
    return best;
}

struct Row {
    double parse = 0;
    double tags = 0;
    double rules = 0;
};

Row measure_language(const parse::Language& full, const std::string& source,
                     std::string_view only) {
    // Tags-only: the language's tags.scm without its facts query (and so
    // without the locals query only the facts read).
    auto spec = full.spec();
    spec.rules.facts_query = {};
    spec.rules.injections_query = {};
    std::vector<parse::LanguageSpec> specs;
    specs.push_back(std::move(spec));
    const parse::LanguageRegistry tags_registry(std::move(specs));
    const auto& tags_only = *tags_registry.find(full.id());
    (void)full.queries(); // compile queries outside the timed region
    (void)tags_only.queries();

    Row row;
    if (only.empty() || only == "parse") {
        row.parse = measure_parse(full, source);
    }
    if (only.empty() || only == "tags") {
        row.tags = measure(tags_only, source);
    }
    if (only.empty() || only == "rules") {
        row.rules = measure(full, source);
    }
    return row;
}

} // namespace

int main(int argc, char** argv) {
    double megabytes = 0.9;
    std::string_view only;
    std::vector<std::string> languages;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg.starts_with("--only=")) {
            only = arg.substr(7);
        } else if (char* end = nullptr; std::strtod(argv[i], &end) > 0 && *end == '\0') {
            megabytes = std::strtod(argv[i], nullptr);
        } else {
            languages.emplace_back(arg);
        }
    }
    if (languages.empty()) {
        languages.emplace_back("typescript");
    }

    bool on_target = true;
    std::printf("%.2f MiB per language, best of %d, MB/s/core (tags-only target %.1f)\n", megabytes,
                kRuns, kTargetMbPerSecond);
    std::printf("%-12s %8s %10s %11s\n", "language", "parse", "tags-only", "with rules");
    for (const auto& id : languages) {
        const auto* language = parse::LanguageRegistry::builtin().find(id);
        const auto unit = fixture(id);
        if (language == nullptr || unit.empty()) {
            std::fprintf(stderr, "no language or no fixture for '%s' under %s\n", id.c_str(),
                         ULSP_ANALYSIS_FIXTURES);
            return 2;
        }
        std::string source;
        while (static_cast<double>(source.size()) < megabytes * kMebibyte) {
            source += unit;
        }
        const Row row = measure_language(*language, source, only);
        std::printf("%-12s %8.2f %10.2f %11.2f\n", id.c_str(), row.parse, row.tags, row.rules);
        std::fflush(stdout);
        on_target = on_target && (row.tags == 0 || row.tags >= kTargetMbPerSecond);
    }
#if defined(NDEBUG)
    return on_target ? 0 : 1;
#else
    return 0; // unoptimised: report only
#endif
}
