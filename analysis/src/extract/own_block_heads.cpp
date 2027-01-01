#include "own_block_heads.hpp"

#include "analysis/extract/own_blocks.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <string>

namespace ulsp::analysis::extract::detail {
namespace {

/// Whether `part` is what the node around it has as `field`, a node of kind `type`; it is that
/// node then.
bool climbs(TSNode& part, std::string_view type, std::string_view field) {
    const auto around = parse::parent_of(part);
    if (parse::type_of(around) != type || !ts_node_eq(parse::field(around, field), part)) {
        return false;
    }
    part = around;
    return true;
}

/// `impl desk::Till<u8>`, `impl Shop for Till`, and what `&'a Till` and `&&Till` have, which is
/// Till's as well.
bool heads_impl(TSNode name) {
    climbs(name, "scoped_type_identifier", "name");
    climbs(name, "generic_type", "type");
    while (climbs(name, "reference_type", "type")) {
    }
    return climbs(name, "impl_item", "type");
}

/// `Inner` of `extension Outer.Inner<Int>`.
bool heads_extension(TSNode name) {
    auto type = parse::parent_of(name);
    return parse::type_of(type) == "user_type" && climbs(type, "class_declaration", "name") &&
           parse::type_of(parse::field(type, "declaration_kind")) == "extension" &&
           std::ranges::none_of(parse::siblings_after(name), [](TSNode part) {
               return parse::type_of(part) == "type_identifier";
           });
}

/// `defimpl Shop, for: Till`, `defimpl Shop, for: [Till, Desk]`.
bool heads_defimpl(TSNode name, std::string_view source) {
    if (const auto list = parse::parent_of(name); parse::type_of(list) == "list") {
        name = list;
    }
    if (!climbs(name, "pair", "value") ||
        !parse::node_text(parse::field(name, "key"), source).starts_with("for:")) {
        return false;
    }
    const auto call = parse::parent_of(parse::parent_of(parse::parent_of(name)));
    return parse::type_of(call) == "call" &&
           parse::node_text(parse::field(call, "target"), source) == "defimpl";
}

} // namespace

std::uint8_t own_block_mark(std::string_view language, TSNode name, std::string_view source) {
    const bool heads = language == "rust"     ? heads_impl(name)
                       : language == "swift"  ? heads_extension(name)
                       : language == "elixir" ? heads_defimpl(name, source)
                                              : false;
    return heads ? kBlockHead : std::uint8_t{0};
}

std::uint32_t ExtendedTypes::of(TSNode owner, TSNode more, std::uint32_t around) {
    std::string type(parse::node_text(owner, source_));
    if (!ts_node_is_null(more)) {
        type += ".";
        type += parse::node_text(more, source_);
    }
    for (auto scope = around; scope != kNone; scope = f_.defs.parent[scope]) {
        const auto own =
            called(std::string(f_.str(f_.defs.qualified_name[scope])).append("::").append(type));
        if (own != kNone || f_.defs.kind[scope] == DefKind::module) {
            return own;
        }
    }
    return called(type);
}

std::uint32_t ExtendedTypes::called(std::string_view qualified) {
    // Asked each time: the text of the names moves as more is added to it.
    const auto name = [this](std::uint32_t d) { return f_.str(f_.defs.qualified_name[d]); };
    if (!types_) {
        types_.emplace();
        for (std::uint32_t d = 0; d < f_.defs.size(); ++d) {
            if (names_type(f_.defs.kind[d])) {
                types_->push_back(d);
            }
        }
        std::ranges::stable_sort(*types_, {}, name);
    }
    const auto at = std::ranges::lower_bound(*types_, qualified, {}, name);
    return at != types_->end() && name(*at) == qualified ? *at : kNone;
}

} // namespace ulsp::analysis::extract::detail
