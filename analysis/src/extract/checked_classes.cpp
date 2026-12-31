#include "checked_classes.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"

#include <algorithm>

namespace ulsp::analysis::extract::detail {
namespace {

constexpr std::string_view kWord = "instanceof";

/// `Till` of `(Till)`.
TSNode bare(TSNode value) {
    while (parse::type_of(value) == "parenthesized_expression") {
        TSNode inner{};
        for (const TSNode each : parse::named_children(value)) {
            inner = ts_node_is_null(inner) && !ts_node_is_extra(each) ? each : inner;
        }
        value = inner;
    }
    return value;
}

} // namespace

CheckedClasses::CheckedClasses(std::string_view source) {
    for (auto at = source.find(kWord); at != std::string_view::npos;
         at = source.find(kWord, at + kWord.size())) {
        words_.push_back(static_cast<std::uint32_t>(at));
    }
}

bool CheckedClasses::has(TSNode name) {
    if (words_.empty()) {
        return false;
    }
    if (tree_ != name.tree) {
        read(ts_tree_root_node(name.tree));
    }
    return std::ranges::binary_search(names_, name.id);
}

void CheckedClasses::read(TSNode root) {
    tree_ = root.tree;
    names_.clear();
    const auto end = std::ranges::lower_bound(words_, ts_node_end_byte(root));
    for (auto at = std::ranges::lower_bound(words_, ts_node_start_byte(root)); at != end; ++at) {
        const auto word = ts_node_descendant_for_byte_range(
            root, *at, *at + static_cast<std::uint32_t>(kWord.size()));
        const auto check = parse::type_of(word) == kWord ? parse::parent_of(word) : TSNode{};
        if (parse::type_of(check) != "binary_expression") {
            continue;
        }
        const auto right = bare(parse::field(check, "right"));
        names_.push_back(right.id);
        if (parse::type_of(right) == "member_expression") {
            for (const TSNode part : parse::children(right)) {
                names_.push_back(part.id);
            }
        }
    }
    std::ranges::sort(names_);
}

} // namespace ulsp::analysis::extract::detail
