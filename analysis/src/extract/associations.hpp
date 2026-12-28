// The class a framework reads out of a member's name: `@reference.association`.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_ASSOCIATIONS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_ASSOCIATIONS_HPP

#include "engine/plugin/compile_rules.hpp"

#include <tree_sitter/api.h>

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// `Foo::Bar`: `path` is `Foo`, `::` of a `::Bar`, empty of a `Bar`.
struct AssociatedClass {
    std::string name;
    std::string path;
};

/// What the symbol or string `node` names: `:line_item` a `LineItem`, `:line_items` too where
/// `many` says how a name of several reads for one, `"Foo::Bar"` that. No name: neither.
AssociatedClass associated_class(TSNode node, std::string_view source,
                                 const std::vector<plugin::SingularEnding>* many);

/// What a model calls an association, of which `node` is the symbol or the string that says the
/// class: `author` of `belongs_to :author, class_name: "User"`, and with kSeveral behind it one of
/// several, `lines[]` of `has_many :lines`.
std::string association_name(TSNode node, std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_ASSOCIATIONS_HPP
