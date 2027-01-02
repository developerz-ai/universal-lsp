#include "engine/core/error.hpp"
#include "engine/index/affected.hpp"
#include "engine/index/extract_job.hpp"
#include "index/test_files.hpp"

#include <algorithm>

namespace ulsp::indexer {

std::optional<std::vector<std::uint32_t>> outside_tests(const IndexSnapshot& snap,
                                                        const workspace::Config& config) {
    const auto& outside = config.outside();
    if (!outside) {
        return std::nullopt;
    }
    const TestFiles tests(snap);
    std::vector<bool> matched(outside->size(), false);
    bool oversized = false;
    for (const auto& file : tests.over_limit({})) {
        if (file.unknown) {
            continue; // data, which starts no program: a pattern of nothing else matches no test
        }
        for (std::size_t i = 0; i < matched.size(); ++i) {
            if ((*outside)[i].pattern.covers(file.path)) {
                matched[i] = oversized = true;
            }
        }
    }
    std::vector<std::uint32_t> out;
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        bool named = false;
        for (std::size_t i = 0; i < matched.size(); ++i) {
            if ((*outside)[i].pattern.covers(snap.files()[file]->path) && tests.runs(file)) {
                matched[i] = named = true;
            }
        }
        if (named) {
            out.push_back(file);
        }
    }
    if (const auto none = std::ranges::find(matched, false); none != matched.end()) {
        if (!snap.status().whole()) {
            return std::nullopt; // its test may be a file that is not read yet
        }
        const auto& entry = (*outside)[static_cast<std::size_t>(none - matched.begin())];
        throw core::ConfigError(
            "workspace::Config",
            entry.where + ": affected.outside entry '" + entry.text + "' matches no test file",
            "name the tests that start the program, relative to the workspace, or write "
            "outside = [] when none does (schema: docs/engine/config.md)");
    }
    return oversized ? std::nullopt : std::optional{std::move(out)};
}

} // namespace ulsp::indexer
