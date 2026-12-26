// What the files of a workspace have of a query's words, read from their bytes: for the
// files no index has yet (session/demand.cpp picks from them).
#ifndef ULSP_ENGINE_SRC_SESSION_DEMAND_SCAN_HPP
#define ULSP_ENGINE_SRC_SESSION_DEMAND_SCAN_HPP

#include "engine/session/demand.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::session::detail {

/// Which of the tokens a file has: bit i is tokens[i].
struct Evidence {
    std::uint64_t defined = 0; // a line of it defines what they name
    std::uint64_t words = 0;   // it has them as words of their own
    std::uint64_t parts = 0;   // it has them at all, be it within longer words
};

struct Scan {
    /// More tokens than this are not looked for.
    static constexpr std::size_t max_tokens = 64;

    std::span<const std::string> paths; // repo-relative
    const std::filesystem::path& root;
    std::span<const std::string> tokens;
    const DemandLimits& limits;
    const analysis::parse::LanguageRegistry& languages;
    core::BackgroundPool& pool;
    const std::stop_token& stop;
};

/// `parts` and `words` of each path. Reads every file once; nothing is found in one that is
/// unreadable or larger than `max_scan_file_bytes`.
std::vector<Evidence> look_for_words(const Scan& scan);

/// Fills in `defined` for the files with words: the lines a definition may have the name in
/// are given, each alone, to the queries of the file's language, so what a definition is the
/// plugin says. One that needs its neighbours to be read as one (PHP before `<?php`, Lua's
/// `function` without its `end`) is not seen. The tokens that the fewest files have go first,
/// `max_judged_lines` in all.
void look_for_definitions(const Scan& scan, std::span<Evidence> evidence);

} // namespace ulsp::session::detail

#endif // ULSP_ENGINE_SRC_SESSION_DEMAND_SCAN_HPP
