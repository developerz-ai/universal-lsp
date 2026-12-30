#include "provided.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/query_runner.hpp"
#include "generator.hpp"

#include <algorithm>
#include <string>
#include <string_view>

namespace ulsp::analysis::types::detail {

bool Provisions::provider(TSNode name) const {
    return !known_.providers.empty() && !ts_node_is_null(name) &&
           std::ranges::binary_search(known_.providers, ts_node_start_byte(name));
}

TermId Provisions::fills(TSNode name) const {
    if (known_.parameters.empty()) {
        return kNoId;
    }
    auto text = parse::node_text(name, source_);
    // Ruby's `create(:till)`, `FactoryBot.create("till")`.
    const bool quoted = text.size() > 1 && (text.front() == '"' || text.front() == '\'');
    const std::uint32_t before = quoted || text.starts_with(':') ? 1 : 0;
    if (!std::ranges::binary_search(known_.parameters, ts_node_start_byte(name) + before)) {
        return kNoId;
    }
    text = text.substr(before, text.size() - before - (quoted ? 1 : 0));
    return store_.external(store_.intern(std::string(extract::kProvidedType) + std::string(text)));
}

TermId Provisions::asked_for(std::span<const TSNode> arguments) const {
    for (const auto name : arguments) {
        if (const auto made = fills(name); made != kNoId) {
            return made;
        }
    }
    return kNoId;
}

/// `yield store`, the statement a provider hands its value on by: typed here, else false.
bool Generator::hands_on(TSNode n, int depth) {
    if (fns_.empty() || fns_.back().yielded == kNoId ||
        std::string_view(ts_node_type(n)) != "yield") {
        return false;
    }
    const auto values = named(n);
    auto given = values.empty() ? nil() : expr(values.front(), depth + 1);
    if (!values.empty() && ts_node_child_count(n) != 2) { // `yield from stores()`
        given = store_.unknown();
    }
    equal(fns_.back().yielded, given, n, "yield");
    return true;
}

TermId Provisions::handed_on(TermId declared, TermId yielded, bool annotated) const {
    if (yielded == kNoId || !annotated) {
        return yielded == kNoId ? declared : yielded;
    }
    // `-> Iterator[Store]`, `-> Generator[Store, None, None]`: what each round gives.
    const auto& type = store_.term(store_.shallow_const(declared));
    return type.kind == TermKind::nominal && type.count != 0
               ? store_.args(store_.shallow_const(declared))[0]
               : store_.unknown();
}

} // namespace ulsp::analysis::types::detail
