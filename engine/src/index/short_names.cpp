#include "index/short_names.hpp"

#include "engine/index/callers.hpp"
#include "engine/index/name_family.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::RefContext;
using analysis::index::Row;

std::string_view shortened(const analysis::extract::ExtractionRules& rules, std::string_view name) {
    const std::string_view suffix = rules.attribute_suffix;
    return name.size() > suffix.size() && name.ends_with(suffix)
               ? name.substr(0, name.size() - suffix.size())
               : name;
}

std::string_view shortened(const IndexSnapshot& snap, Row row, std::string_view name) {
    const auto* language = snap.languages().find(snap.symbols().language(row));
    return language == nullptr ? name : shortened(language->rules(), name);
}

std::string_view short_name(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    if (!analysis::graph::names_type(t.kind[row])) {
        return {};
    }
    const auto name = t.name(row);
    const auto brief = shortened(snap, row, name);
    return brief.size() == name.size() ? std::string_view{} : brief;
}

bool by_short_name(const IndexSnapshot& snap, const analysis::extract::FileFacts& facts,
                   std::uint32_t ref, Row target) {
    if (facts.refs.context[ref] != RefContext::decorate ||
        facts.language != snap.symbols().language(target)) {
        return false;
    }
    const auto brief = short_name(snap, target);
    return !brief.empty() && facts.written(ref) == brief;
}

std::vector<ReferenceSite> family_short_sites(const IndexSnapshot& snap, const NameFamily& family) {
    std::vector<ReferenceSite> out;
    for (const auto node : family.nodes) {
        std::ranges::move(short_sites(snap, node), std::back_inserter(out));
    }
    const auto place = [](const ReferenceSite& site) { return std::pair(site.file, site.begin); };
    std::ranges::sort(out, {}, place);
    const auto again = std::ranges::unique(out, {}, place);
    out.erase(again.begin(), again.end());
    return out;
}

} // namespace ulsp::indexer
