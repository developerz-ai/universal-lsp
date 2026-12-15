// What the literal prefilter and the single parse buy `structural_search`, on
// real files: every file of one language under <root>, read once, then timed
// (a) parsing each file for the pattern, as before the prefilter,
// (b) parsing only the files the byte search lets through,
// and, with a rule, (c) one parse per pattern and rule against (d) one parse
// for all of them. Not a ctest: timing in a debug build means nothing.
//   engine_structural_bench <root> <lang> <ext> <pattern> [inside-rule] [rounds]
#include "engine/index/structural.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::indexer::StructuralPattern;
constexpr auto all = static_cast<std::size_t>(-1);

template <class F>
double best_ms(int rounds, const F& run) {
    double best = 0;
    for (int i = 0; i < rounds; ++i) {
        const auto start = std::chrono::steady_clock::now();
        run();
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count();
        best = i == 0 ? ms : std::min(best, ms);
    }
    return best;
}

bool skipped(const fs::path& dir) {
    const auto name = dir.filename().string();
    return name.starts_with(".") || name == "build" || name == "node_modules";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 5) {
        std::cerr << "usage: engine_structural_bench <root> <lang> <ext> <pattern> "
                     "[inside-rule] [rounds]\n";
        return 2;
    }
    const auto* language = ulsp::analysis::parse::LanguageRegistry::builtin().find_by_name(argv[2]);
    if (language == nullptr) {
        std::cerr << "no language named " << argv[2] << "\n";
        return 2;
    }
    const std::string ext = argv[3];
    const std::string inside = argc > 5 ? argv[5] : "";
    const int rounds = argc > 6 ? std::stoi(argv[6]) : 5;

    std::vector<std::string> texts;
    std::size_t bytes = 0;
    for (auto it = fs::recursive_directory_iterator(argv[1]);
         it != fs::recursive_directory_iterator(); ++it) {
        if (it->is_directory() && skipped(it->path())) {
            it.disable_recursion_pending();
        } else if (it->is_regular_file() && it->path().extension() == ext) {
            std::ifstream in(it->path(), std::ios::binary);
            std::ostringstream text;
            text << in.rdbuf();
            bytes += text.str().size();
            texts.push_back(text.str());
        }
    }

    const StructuralPattern pattern(*language, argv[4]);
    std::size_t matches = 0;
    std::size_t parsed = 0;
    const double every = best_ms(rounds, [&] {
        matches = 0;
        for (const auto& text : texts) {
            matches += pattern.find(text, all, {}).size();
        }
    });
    std::size_t filtered_matches = 0;
    const double filtered = best_ms(rounds, [&] {
        filtered_matches = 0;
        parsed = 0;
        for (const auto& text : texts) {
            if (pattern.may_match(text)) {
                ++parsed;
                filtered_matches += pattern.find(text, all, {}).size();
            }
        }
    });
    std::cout << texts.size() << " " << ext << " files, " << bytes / 1024 << " KiB; pattern `"
              << argv[4] << "`, literals " << pattern.literals().size() << "\n"
              << "parse every file:        " << every << " ms, " << matches << " matches\n"
              << "prefilter, then parse:   " << filtered << " ms, " << filtered_matches
              << " matches, " << parsed << " files parsed (" << every / filtered << "x)\n";
    if (matches != filtered_matches) {
        std::cerr << "the prefilter dropped a match\n";
        return 1;
    }
    if (inside.empty()) {
        return 0;
    }

    // The rule's cost alone: both arms skip the same files (the prefilter),
    // run the rule's query only when the pattern matched, and filter. They
    // differ in one thing: a parse per pattern (before) or one for both.
    ulsp::indexer::StructuralRuleSpec spec;
    spec.inside = inside;
    const StructuralPattern rule(*language, inside);
    const ulsp::indexer::StructuralRules rules(*language, spec);
    std::size_t kept_per_rule = 0;
    const double per_rule = best_ms(rounds, [&] {
        kept_per_rule = 0;
        for (const auto& text : texts) {
            if (!pattern.may_match(text) || !rule.may_match(text)) {
                continue;
            }
            const auto found = pattern.find(text, all, {});
            if (found.empty()) {
                continue;
            }
            const auto outer = rule.find(text, all, {});
            kept_per_rule +=
                static_cast<std::size_t>(std::ranges::count_if(found, [&](const auto& m) {
                    return std::ranges::any_of(outer, [&](const auto& o) {
                        return o.start_byte <= m.start_byte && m.end_byte <= o.end_byte &&
                               o.depth < m.depth;
                    });
                }));
        }
    });
    std::size_t kept = 0;
    const double once = best_ms(rounds, [&] {
        kept = 0;
        for (const auto& text : texts) {
            kept += rules.find(pattern, text, all, {}).size();
        }
    });
    if (kept != kept_per_rule) {
        std::cerr << "the two arms disagree: " << kept_per_rule << " and " << kept << " kept\n";
        return 1;
    }
    std::cout << "rule inside `" << inside << "`\n"
              << "one parse per pattern:   " << per_rule << " ms, " << kept_per_rule << " kept\n"
              << "one parse for all:       " << once << " ms, " << kept << " kept ("
              << per_rule / once << "x)\n";
    return 0;
}
