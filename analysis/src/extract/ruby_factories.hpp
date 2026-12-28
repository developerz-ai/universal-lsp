// FactoryBot and Fabrication: which class a factory makes, `factory :till` a Till, and which of a
// file's calls are given what one makes (`@provider` and `@reference.provided` of the plugin).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUBY_FACTORIES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUBY_FACTORIES_HPP

#include <tree_sitter/api.h>

#include <string>
#include <string_view>
#include <unordered_set>

namespace ulsp::analysis::extract::detail {

/// By node id: each `:till` that a file is given what its factory makes for.
using FactoryNames = std::unordered_set<const void*>;

/// What `factory :till do ... end` makes, as Defs::type has it: `::Till`, a constant of the top
/// level, or what `class: Shop::Till` says; where another factory says it (`parent: :box`, or the
/// one it is written in), kProvidedType and the name of that. "" for any other call, and where
/// nothing here says it: never a guess by its name.
std::string factory_makes(TSNode call, std::string_view source);

/// Whether `name`, of an `@reference.association`, says the class: false for the `:open_till` of a
/// factory that says it otherwise.
bool says_class(TSNode name, std::string_view source);

/// What `create(:till)` has the type of, where its name is one of `names`: extract::kProvidedType
/// and the factory's name. "" for any other call.
std::string made_by_factory(TSNode call, std::string_view source, const FactoryNames& names);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUBY_FACTORIES_HPP
