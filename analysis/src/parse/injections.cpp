#include "analysis/parse/injections.hpp"

#include <algorithm>
#include <map>
#include <string>

namespace ulsp::analysis::parse {

InjectionScan find_injections(const CompiledQuery& injections, TSNode root, std::string_view source,
                              const RunOptions& options) {
    const auto content_id = injections.capture_id("injection.content");
    const auto language_id = injections.capture_id("injection.language");
    InjectionScan scan;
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
        if (injections.property(match.pattern, "injection.combined").has_value()) {
            const auto [it, inserted] = combined.try_emplace(language, scan.regions.size());
            if (inserted) {
                scan.regions.push_back({language, {}});
            }
            auto& target = scan.regions[it->second].ranges;
            target.insert(target.end(), ranges.begin(), ranges.end());
        } else {
            scan.regions.push_back({std::move(language), std::move(ranges)});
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
