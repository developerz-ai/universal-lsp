#include "extraction_text.hpp"

#include "analysis/parse/rooted_patterns.hpp"

#include <cstdint>
#include <utility>

namespace ulsp::analysis::parse {
namespace {

/// The lists that declare type parameters, for extract/type_parameters.hpp: as
/// patterns of this query they cost next to nothing, a walk of their own 5%.
std::string type_parameter_patterns(const TSLanguage* language, std::string_view id) {
    if (id == "cpp") { // CppLookup reads its templates
        return {};
    }
    const auto pattern = [&](std::string_view type) {
        const auto known = ts_language_symbol_for_name(
            language, type.data(), static_cast<std::uint32_t>(type.size()), true);
        return known == 0 ? std::string{} : "(" + std::string(type) + ") @_type_parameters\n";
    };
    auto out = pattern(id == "python" ? "type_parameter" : "type_parameters") +
               pattern("type_parameter_list");
    if (id == "go") { // `func (b *Box[T]) M()`
        out += pattern("method_declaration");
    }
    return out;
}

} // namespace

ExtractionText extraction_text(const TSLanguage* language, std::string_view tags,
                               std::string_view facts, std::string_view id) {
    auto routes = split_route_patterns(facts);
    const auto root = root_node_type(language);
    const auto tag_parts = split_rooted_patterns(tags, root);
    const auto fact_parts = split_rooted_patterns(routes.rest, root);

    ExtractionText out;
    out.facts_at = tag_parts.anywhere.size();
    out.anywhere = tag_parts.anywhere + '\n' + fact_parts.anywhere;
    out.own_at = out.anywhere.size();
    if (!tag_parts.rooted.empty() || !fact_parts.rooted.empty()) {
        out.anywhere += "\n(" + root + ") @_root\n";
        out.rooted_facts_at = tag_parts.rooted.size();
        out.rooted = tag_parts.rooted + '\n' + fact_parts.rooted;
    }
    // The rules may end in a comment.
    out.anywhere += '\n' + type_parameter_patterns(language, id);
    out.routes = std::move(routes.routes);
    out.route_text = std::move(routes.text);
    return out;
}

} // namespace ulsp::analysis::parse
