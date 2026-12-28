#include "analysis/parse/injections.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>

namespace ulsp::analysis::parse {
namespace {

/// Whether each pattern says the text it needs (`#set! injection.text "~H|~L"`) and `source`
/// has none of it: most files of a language that can hold a template hold none.
bool holds_none(const CompiledQuery& injections, std::string_view source) {
    for (std::uint32_t pattern = 0; pattern < injections.pattern_count(); ++pattern) {
        auto texts = injections.property(pattern, "injection.text").value_or("");
        if (texts.empty()) {
            return false;
        }
        while (!texts.empty()) {
            const auto end = std::min(texts.find('|'), texts.size());
            if (source.find(texts.substr(0, end)) != std::string_view::npos) {
                return false;
            }
            texts.remove_prefix(std::min(end + 1, texts.size()));
        }
    }
    return true;
}

TSSymbol symbol_named(const CompiledQuery& injections, const TSLanguage* language,
                      std::string_view type) {
    const auto symbol = ts_language_symbol_for_name(language, type.data(),
                                                    static_cast<std::uint32_t>(type.size()), true);
    // No node is of a supertype's own symbol: taken for one, the query would never run. And any
    // beginning of "ERROR", the empty one too, is given the symbol of an error.
    if (symbol == 0 || ts_language_symbol_name(language, symbol) != type ||
        ts_language_symbol_type(language, symbol) == TSSymbolTypeSupertype) {
        throw core::ConfigError("parse::InjectionNodes",
                                injections.what() + ": #set! injection.node names '" +
                                    std::string(type) + "', which no node of the grammar is",
                                "write a node type of the pattern, or `parent/child`");
    }
    return symbol;
}

} // namespace

InjectionNodes::InjectionNodes(const CompiledQuery& injections, const TSLanguage* language) {
    bool every = true;
    for (std::uint32_t pattern = 0; pattern < injections.pattern_count(); ++pattern) {
        const auto said = injections.property(pattern, "injection.node");
        if (!said) {
            every = false; // and what the patterns after it say is checked all the same
            continue;
        }
        const auto slash = said->find('/');
        const bool below = slash != std::string_view::npos;
        wanted_.push_back(
            {.node = symbol_named(injections, language, below ? said->substr(slash + 1) : *said),
             .parent =
                 below ? symbol_named(injections, language, said->substr(0, slash)) : TSSymbol{0}});
    }
    if (!every) {
        wanted_.clear();
    }
}

InjectionScan find_injections(const CompiledQuery& injections, TSNode root, std::string_view source,
                              const RunOptions& options) {
    const auto content_id = injections.capture_id("injection.content");
    const auto language_id = injections.capture_id("injection.language");
    InjectionScan scan;
    if (holds_none(injections, source)) {
        return scan;
    }
    std::map<std::string, std::size_t> combined; // language name -> region index

    scan.run = run_query(injections, root, source, options, [&](const Match& match) {
        std::string language(injections.property(match.pattern, "injection.language").value_or(""));
        std::vector<TSRange> ranges;
        for (const auto& c : match.captures) {
            if (c.id == language_id && language.empty()) {
                language = std::string(node_text(c.node, source));
            } else if (c.id == content_id &&
                       ts_node_end_byte(c.node) > ts_node_start_byte(c.node)) {
                ranges.push_back({ts_node_start_point(c.node), ts_node_end_point(c.node),
                                  ts_node_start_byte(c.node), ts_node_end_byte(c.node)});
            }
        }
        if (language.empty() || ranges.empty()) {
            return;
        }
        const bool apart = injections.property(match.pattern, "injection.apart").has_value();
        if (injections.property(match.pattern, "injection.combined").has_value()) {
            const auto [it, inserted] = combined.try_emplace(language, scan.regions.size());
            if (inserted) {
                scan.regions.push_back({language, {}, apart});
            }
            auto& target = scan.regions[it->second].ranges;
            target.insert(target.end(), ranges.begin(), ranges.end());
        } else {
            scan.regions.push_back({std::move(language), std::move(ranges), apart});
        }
    });

    for (auto& region : scan.regions) {
        std::ranges::sort(region.ranges, {}, &TSRange::start_byte);
        // Overlapping content (a capture nested in another) would make
        // ts_parser_set_included_ranges reject the whole set; keep the outer one.
        std::vector<TSRange> merged;
        for (const auto& r : region.ranges) {
            if (!merged.empty() && r.start_byte < merged.back().end_byte) {
                if (r.end_byte > merged.back().end_byte) {
                    merged.back().end_byte = r.end_byte;
                    merged.back().end_point = r.end_point;
                }
                continue;
            }
            merged.push_back(r);
        }
        region.ranges = std::move(merged);
    }
    return scan;
}

} // namespace ulsp::analysis::parse
