// The golden fixtures as a corpus: one sample per language, for the suites
// that run a property over every language (robustness, incremental reparse).
#ifndef ULSP_TESTS_ANALYSIS_FIXTURE_CORPUS_HPP
#define ULSP_TESTS_ANALYSIS_FIXTURE_CORPUS_HPP

#include "support.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

namespace ulsp::analysis::test {

struct Sample {
    std::string language; // the registry id, which is the fixture directory's name
    std::string source;
};

/// `fixtures/<language>/sample.*` for every language directory, by name.
inline std::vector<Sample> fixture_corpus(const std::string& fixtures) {
    namespace fs = std::filesystem;
    std::vector<Sample> out;
    for (const auto& dir : fs::directory_iterator(fixtures)) {
        if (!dir.is_directory() ||
            parse::LanguageRegistry::builtin().find(dir.path().filename().string()) == nullptr) {
            continue; // search/: another suite's corpus
        }
        for (const auto& file : fs::directory_iterator(dir.path())) {
            const auto name = file.path().filename().string();
            if (file.is_regular_file() && !name.ends_with(".facts.txt")) {
                out.push_back({dir.path().filename().string(), read_file(file.path().string())});
            }
        }
    }
    std::ranges::sort(out, {}, &Sample::language);
    return out;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_FIXTURE_CORPUS_HPP
