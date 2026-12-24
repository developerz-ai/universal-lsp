// The places whose grammar node does not say what the name is there: a string that the
// language reads names from.
#include "analysis/parse/format_names.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::parse::node_text;
using analysis::parse::parent_of;

std::optional<NamePlace> NameSyntax::read_by_a_string(Tree& tree, TSNode node, std::uint32_t begin,
                                                      std::string_view name) {
    if (tree.language->id() != "rust") {
        return std::nullopt;
    }
    TSNode literal = node;
    while (!std::string_view(ts_node_type(literal)).ends_with("string_literal")) {
        literal = analysis::parse::parent_of(literal);
        if (ts_node_is_null(literal)) {
            return std::nullopt; // a comment
        }
    }
    const TSNode above = analysis::parse::parent_of(literal);
    if (ts_node_is_null(above) || std::string_view(ts_node_type(above)) != "token_tree") {
        return std::nullopt; // no macro is given it
    }
    const auto read = analysis::parse::format_names(node_text(literal, text_));
    if (std::ranges::find(read, begin - ts_node_start_byte(literal),
                          &analysis::parse::FormatName::begin) == read.end()) {
        return std::nullopt;
    }
    // `#[error("{code}")]` over a struct reads its field.
    for (TSNode outer = above; !ts_node_is_null(outer); outer = analysis::parse::parent_of(outer)) {
        if (std::string_view(ts_node_type(outer)) == "attribute_item") {
            return NamePlace{NamePlace::Kind::key, {}, false};
        }
    }
    const auto* index = locals(tree);
    const auto* local = index == nullptr ? nullptr : index->definition(name, begin);
    if (local == nullptr || index->scopes()[local->scope].file_scope) {
        return NamePlace{NamePlace::Kind::plain, {}, false};
    }
    NamePlace place{NamePlace::Kind::local, {}, false};
    place.declared = static_cast<std::uint32_t>(local->position);
    return place;
}

} // namespace ulsp::indexer
