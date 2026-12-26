#include "rust_given_items.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "interner.hpp"
#include "rust_attributes.hpp"

#include <algorithm>
#include <array>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

/// Calls in calls: `cfg_net! { cfg_unix! { fn f() {} } }` is two. What is deeper stays tokens:
/// each level is parsed once more.
constexpr int kMaxNesting = 4;

/// Where an item stands, which says what can be one.
enum class Place : std::uint8_t {
    module,
    type,     // in an `impl`
    contract, // in a trait or an `extern` block
};

Text type_of(TSNode node) {
    return ts_node_is_null(node) ? Text{} : Text(ts_node_type(node));
}

template <std::size_t N>
bool one_of(Text type, const std::array<Text, N>& types) {
    return std::ranges::find(types, type) != types.end();
}

/// The macro call `statement` is: `m! { .. }`, `m!(..);`. Null where it is none.
TSNode call_of(TSNode statement) {
    if (type_of(statement) == "expression_statement") {
        statement = ts_node_named_child(statement, 0);
    }
    return type_of(statement) == "macro_invocation" ? statement : TSNode{};
}

/// `fn f(&self)`: of a type or a trait.
bool takes_self(TSNode function) {
    const auto parameters = ts_node_child_by_field_name(function, "parameters", 10);
    return type_of(ts_node_named_child(parameters, 0)) == "self_parameter";
}

/// `node` declares something in `place`.
bool declares(TSNode node, Place place) {
    static constexpr std::array items{
        Text{"const_item"},       Text{"enum_item"},   Text{"extern_crate_declaration"},
        Text{"foreign_mod_item"}, Text{"impl_item"},   Text{"macro_definition"},
        Text{"mod_item"},         Text{"static_item"}, Text{"struct_item"},
        Text{"trait_item"},       Text{"type_item"},   Text{"union_item"},
        Text{"use_declaration"}};
    static constexpr std::array members{Text{"const_item"}, Text{"function_item"},
                                        Text{"type_item"}};
    static constexpr std::array promised{Text{"const_item"}, Text{"function_item"},
                                         Text{"function_signature_item"}, Text{"static_item"},
                                         Text{"type_item"}};
    const auto type = type_of(node);
    switch (place) {
    case Place::module:
        return one_of(type, items) || (type == "function_item" && !takes_self(node));
    case Place::type:
        return one_of(type, members);
    case Place::contract:
        return one_of(type, promised);
    }
    return false;
}

/// What may stand among items and declares nothing.
bool stands_by(TSNode node) {
    static constexpr std::array others{Text{"attribute_item"}, Text{"inner_attribute_item"},
                                       Text{"empty_statement"}, Text{"line_comment"},
                                       Text{"block_comment"}};
    return one_of(type_of(node), others) || !ts_node_is_null(call_of(node));
}

/// What `node` holds items as; nullopt where it holds none.
std::optional<Place> holds(TSNode node) {
    const auto type = type_of(node);
    if (type == "mod_item") {
        return Place::module;
    }
    if (type == "impl_item") {
        return Place::type;
    }
    return type == "trait_item" || type == "foreign_mod_item" ? std::optional(Place::contract)
                                                              : std::nullopt;
}

/// The text between the brackets of `list`, where its first and its last token can be those of
/// a list of items: most of what a macro is given is told apart here, and never parsed.
std::optional<TSRange> may_be_items(TSNode list) {
    static constexpr std::array starts{
        Text{"#"},      Text{"async"}, Text{"const"}, Text{"enum"},       Text{"extern"},
        Text{"fn"},     Text{"impl"},  Text{"mod"},   Text{"pub"},        Text{"static"},
        Text{"struct"}, Text{"trait"}, Text{"type"},  Text{"identifier"}, Text{"union"},
        Text{"unsafe"}, Text{"use"},   Text{"crate"}};
    TSNode opens{};
    TSNode first{};
    TSNode last{}; // before `closes`
    TSNode closes{};
    for (const TSNode token : parse::children(list)) {
        if (ts_node_is_null(opens)) {
            opens = token;
            continue;
        }
        if (!ts_node_is_null(closes)) {
            first = ts_node_is_null(first) ? closes : first;
            last = closes;
        }
        if (!ts_node_is_extra(token)) {
            closes = token;
        }
    }
    if (!one_of(type_of(first), starts) ||
        (type_of(last) != ";" && type_of(last) != "token_tree")) {
        return std::nullopt;
    }
    return TSRange{.start_point = ts_node_end_point(opens),
                   .end_point = ts_node_start_point(closes),
                   .start_byte = ts_node_end_byte(opens),
                   .end_byte = ts_node_start_byte(closes)};
}

} // namespace

class RustGivenItems::Reader {
public:
    Reader(RustGivenItems& out, const TSLanguage* language, Text source,
           const std::stop_token& stop)
        : out_(out), language_(language), source_(source), stop_(stop) {}

    /// Reads the calls among what `root` holds. False on stop.
    bool read(TSNode root, Place place, std::uint32_t outer, int depth) {
        std::vector<std::pair<TSNode, Place>> open{{root, place}};
        while (!open.empty()) {
            const auto [list, here] = open.back();
            open.pop_back();
            std::vector<TSNode> attributes; // right before the node read
            for (const TSNode node : parse::named_children(list)) {
                const auto type = type_of(node);
                if (type == "attribute_item") {
                    attributes.push_back(node);
                    continue;
                }
                if (type == "line_comment" || type == "block_comment") {
                    continue;
                }
                if (const auto held = holds(node)) {
                    open.emplace_back(ts_node_child_by_field_name(node, "body", 4), *held);
                } else if (const auto call = call_of(node); !ts_node_is_null(call)) {
                    if (!add(call, attributes, here, outer, depth)) {
                        return false;
                    }
                }
                attributes.clear();
            }
        }
        return true;
    }

private:
    /// Adds `call` where its text reads as items. False on stop.
    bool add(TSNode call, const std::vector<TSNode>& attributes, Place place, std::uint32_t outer,
             int depth) {
        const auto list = parse::last_named_child(call);
        if (depth == kMaxNesting || type_of(list) != "token_tree" || ts_node_has_error(list)) {
            return true;
        }
        const auto range = may_be_items(list);
        if (!range) {
            return true;
        }
        auto parsed = parse::parse({.language = language_,
                                    .bytes = source_,
                                    .old_tree = nullptr,
                                    .included_ranges = std::span(&*range, 1)},
                                   stop_);
        if (!parsed) {
            return false;
        }
        auto tree = std::move(parsed).value();
        const auto text = ts_tree_root_node(tree.get());
        if (ts_node_has_error(text)) {
            return true;
        }
        const auto id = static_cast<std::uint32_t>(out_.calls_.size());
        const auto items = out_.items_.size();
        for (const TSNode node : parse::named_children(text)) {
            if (declares(node, place)) {
                add_item(node, id);
            } else if (!stands_by(node)) {
                out_.items_.resize(items);
                return true;
            }
        }
        const bool none = out_.items_.size() == items;
        const auto conditional = std::ranges::any_of(
            attributes, [&](TSNode attribute) { return rust_removes(attribute, source_); });
        out_.calls_.push_back({.macro = ts_node_child_by_field_name(call, "macro", 5),
                               .text = {range->start_byte, range->end_byte},
                               .outer = outer,
                               .conditional = conditional});
        if (!read(text, place, id, depth + 1)) {
            return false;
        }
        if (none && out_.calls_.size() == id + 1U) {
            out_.calls_.pop_back(); // it calls other macros, and is given nothing
            return true;
        }
        for (const TSNode attribute : attributes) {
            out_.blanks_.push_back({ts_node_start_byte(attribute), ts_node_end_byte(attribute)});
        }
        out_.blanks_.push_back({ts_node_start_byte(call), range->start_byte});
        out_.blanks_.push_back({range->end_byte, ts_node_end_byte(call)});
        out_.texts_.push_back(std::move(tree));
        return true;
    }

    /// What an `extern` block holds is the module's around it, as if it were given itself.
    void add_item(TSNode item, std::uint32_t call) {
        out_.items_.push_back({ts_node_start_byte(item), call});
        if (type_of(item) == "foreign_mod_item") {
            for (const TSNode foreign :
                 parse::named_children(ts_node_child_by_field_name(item, "body", 4))) {
                out_.items_.push_back({ts_node_start_byte(foreign), call});
            }
        }
    }

    RustGivenItems& out_;
    const TSLanguage* language_;
    Text source_;
    const std::stop_token& stop_;
};

core::Result<RustGivenItems> RustGivenItems::read(const TSLanguage* language, TSNode root,
                                                  std::string_view source,
                                                  const std::stop_token& stop) {
    const auto stopped = [] {
        return core::fail(core::Cancelled("extract::RustGivenItems",
                                          "stop requested during a parse",
                                          "none: the job was superseded or cancelled"));
    };
    RustGivenItems out;
    if (!Reader(out, language, source, stop).read(root, Place::module, kNone, 0)) {
        return stopped();
    }
    if (out.empty()) {
        return out;
    }
    // In document order: modules were read after what stands beside them.
    std::vector<std::uint32_t> order(out.calls_.size());
    std::iota(order.begin(), order.end(), 0U);
    std::ranges::sort(order, {}, [&](std::uint32_t call) { return out.calls_[call].text.begin; });
    std::vector<std::uint32_t> now(order.size());
    std::vector<Call> calls;
    calls.reserve(order.size());
    for (const auto call : order) {
        now[call] = static_cast<std::uint32_t>(calls.size());
        calls.push_back(out.calls_[call]);
        auto& outer = calls.back().outer;
        outer = outer == kNone ? kNone : now[outer];
    }
    out.calls_ = std::move(calls);
    for (auto& item : out.items_) {
        item.call = now[item.call];
    }
    std::ranges::sort(out.items_, {}, &Item::begin);

    std::string shown(source);
    for (const auto blank : out.blanks_) {
        std::replace_if(
            shown.begin() + blank.begin, shown.begin() + blank.end,
            [](char c) { return c != '\n'; }, ' ');
    }
    auto parsed = parse::parse(
        {.language = language, .bytes = shown, .old_tree = nullptr, .included_ranges = {}}, stop);
    if (!parsed) {
        return stopped();
    }
    out.tree_ = std::move(parsed).value();
    return out;
}

std::vector<TSNode> RustGivenItems::names() const {
    std::vector<TSNode> out;
    out.reserve(calls_.size());
    for (const auto& call : calls_) {
        out.push_back(type_of(call.macro) == "scoped_identifier"
                          ? ts_node_child_by_field_name(call.macro, "name", 4)
                          : call.macro);
    }
    return out;
}

void RustGivenItems::into(FileFacts& facts, std::string_view source,
                          std::pmr::memory_resource* scratch) const {
    Interner intern(facts.strings, scratch);
    auto& given = facts.given.edit();
    std::vector<bool> conditional; // by its attributes, or by those of one around it
    for (const auto& call : calls_) {
        given.text.push_back(call.text);
        given.macro.push_back(intern(parse::node_text(call.macro, source)));
        given.outer.push_back(call.outer);
        conditional.push_back(call.conditional || (call.outer != kNone && conditional[call.outer]));
    }
    const auto item_at = [&](std::uint32_t begin) -> const Item* {
        const auto found = std::ranges::lower_bound(items_, begin, {}, &Item::begin);
        return found != items_.end() && found->begin == begin ? &*found : nullptr;
    };
    for (std::uint32_t row = 0; row < facts.defs.size(); ++row) {
        if (const auto* item = item_at(facts.defs.range[row].bytes.begin)) {
            const auto why = conditional[item->call] ? modifier::conditional : modifier::given;
            facts.defs.modifiers[row] |= modifier::given | why;
        }
    }
    auto& imports = facts.imports;
    for (std::uint32_t row = 0; row < imports.size(); ++row) {
        if (const auto* item = item_at(imports.range[row].bytes.begin)) {
            imports.conditional[row] =
                static_cast<std::uint8_t>(imports.conditional[row] | Imports::kGiven |
                                          (conditional[item->call] ? Imports::kConditional : 0U));
        }
    }
}

} // namespace ulsp::analysis::extract::detail
