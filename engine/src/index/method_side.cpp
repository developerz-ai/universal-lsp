#include "index/method_side.hpp"

#include "engine/index/queries.hpp"

#include <algorithm>
#include <string>

namespace ulsp::indexer {
namespace {

/// `#`, where the language tells the two apart; "" for any other, and for no method.
std::string_view instance_separator(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    const auto* language = t.kind[row] == analysis::graph::NodeKind::method
                               ? snap.languages().find(t.language(row))
                               : nullptr;
    return language == nullptr ? std::string_view{} : language->instance_separator();
}

MethodSide side_of(const IndexSnapshot& snap, Row row) {
    if (instance_separator(snap, row).empty()) {
        return MethodSide::unsaid;
    }
    const auto& defs = snap.files()[snap.row_file(row)]->extracted->surface().defs;
    return (defs.modifiers[snap.row_def(row)] & analysis::extract::modifier::static_) != 0
               ? MethodSide::type
               : MethodSide::instance;
}

} // namespace

MethodSide side_written(std::string_view spec) {
    if (spec.ends_with(')')) {
        spec = spec.substr(0, spec.find('('));
    }
    const auto at = spec.find_last_of(".:#");
    if (at == std::string_view::npos || at == 0) {
        return MethodSide::unsaid; // a name alone, or a handle
    }
    if (spec[at] == '#') {
        return MethodSide::instance;
    }
    return spec[at] == '.' || spec[at - 1] == ':' ? MethodSide::type : MethodSide::unsaid;
}

void keep_side(const IndexSnapshot& snap, std::string_view spec, std::vector<Row>& rows) {
    const auto asked = side_written(spec);
    if (asked != MethodSide::unsaid &&
        std::ranges::any_of(rows, [&](Row row) { return side_of(snap, row) == asked; })) {
        std::erase_if(rows, [&](Row row) { return other_side(snap, spec, row); });
    }
}

bool other_side(const IndexSnapshot& snap, std::string_view spec, Row row) {
    const auto asked = side_written(spec);
    const auto is = asked == MethodSide::unsaid ? asked : side_of(snap, row);
    return is != MethodSide::unsaid && is != asked;
}

std::string method_notation(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    const auto name = t.name(row);
    const auto separator = side_of(snap, row) == MethodSide::instance
                               ? instance_separator(snap, row)
                               : std::string_view(".");
    auto owner = t.qualified_name(row);
    owner.remove_suffix(std::min(name.size(), owner.size()));
    owner = owner.substr(0, owner.find_last_not_of(".:") + 1);
    return std::string(owner) + std::string(separator) + std::string(name);
}

} // namespace ulsp::indexer
