// What a definition can be: one closed vocabulary (ADR 0025). A plugin's
// `@definition.<kind>` captures, a symbol's key, the graph's nodes and `search kind:`
// all speak it, and nothing else does.
//
// A kind is an idea, not a keyword: `struct` in C and a Go struct type are one
// kind, and so are a Rust trait and a Java interface. What each language's
// constructs are is the table in docs/plugins/kinds.md. A name here is part of
// every stored symbol handle (ADR 0009): adding one is a major version when a
// definition that has another today would take it.
#ifndef ULSP_ENGINE_PLUGIN_DEFINITION_KINDS_HPP
#define ULSP_ENGINE_PLUGIN_DEFINITION_KINDS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ulsp::plugin {

enum class DefinitionKind : std::uint8_t {
    /// Named only to hold other definitions: a namespace, a Rust `mod`, a Ruby module.
    module,
    /// A type with a body of its own that is none of the next three.
    class_,
    /// A record of fields: C and C++ `struct` and `union`, a Go struct type, a SQL table.
    struct_,
    /// What a type promises: a Rust trait, a Swift protocol, a Go interface type.
    interface,
    enum_,
    /// Any other name for a type: an alias, a `typedef`, a delegate, an associated type.
    type,
    function,
    /// A callable that belongs to a type, at its declaration and its definition;
    /// a constructor too, under the name its language gives it.
    method,
    enum_member,
    /// Holds one value, never assigned again, and not one per instance.
    constant,
    /// Holds a value, in a file or a module.
    variable,
    /// Holds a value of a type or of its instances: a property, an attribute, a column.
    field,
    macro,
    /// A titled part of a file that is no code: a Markdown heading, a TOML table.
    section,
    /// What a web framework serves: `GET /users/:id` (ADR 0022).
    route,
};

/// Spelled as a plugin writes them and an answer prints them, in `DefinitionKind` order.
inline constexpr std::array<std::string_view, 15> definition_kind_names{
    "module",      "class",    "struct",   "interface", "enum",  "type",    "function", "method",
    "enum_member", "constant", "variable", "field",     "macro", "section", "route"};
static_assert(definition_kind_names.size() == static_cast<std::size_t>(DefinitionKind::route) + 1);

/// What is said of a definition, a bit each: the lowest ones are those a keyword can say
/// (modifier_names), the rest are extraction's (analysis/extract/rules.hpp, namespace modifier).
/// The one place that says how many bits there are.
using Modifiers = std::uint32_t;

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_DEFINITION_KINDS_HPP
