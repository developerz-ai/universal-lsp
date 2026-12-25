#ifndef ULSP_ANALYSIS_SRC_PARSE_OFFICIAL_SOURCES_HPP
#define ULSP_ANALYSIS_SRC_PARSE_OFFICIAL_SOURCES_HPP

#include "analysis/grammars.hpp"
#include "analysis/official_languages.hpp"
#include "analysis/parse/extractor_version.hpp"
#include "engine/plugin/official.hpp"

#include <string_view>

namespace ulsp::analysis::parse {

/// The query texts of an official plugin, as the binary holds them.
inline QuerySources official_sources(const OfficialRow& row, const Grammar& grammar) {
    const auto file = [&row](std::string_view path) {
        return path.empty() ? std::string_view{} : plugin::official_file(row.dir, path);
    };
    return {.tags = row.tags.empty() ? grammar.tags_query : file(row.tags),
            .facts = file(row.facts),
            .locals = file(row.locals),
            .injections = file(row.injections),
            .highlights = file(row.highlights)};
}

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_SRC_PARSE_OFFICIAL_SOURCES_HPP
