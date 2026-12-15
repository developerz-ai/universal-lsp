// Tier 3 type rules: what each node type of a grammar means to the
// constraint generator. Declarative, one row per node type, compiled from a
// plugin's `types` table (docs/plugins/schema.md): plugins/lua, plugins/
// typescript, plugins/tsx, plugins/python.
//
// A construct no row describes is unknown, never guessed (spec §6.1).
#ifndef ULSP_ANALYSIS_TYPES_RULES_HPP
#define ULSP_ANALYSIS_TYPES_RULES_HPP

#include "engine/plugin/compile_rules.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types {

/// What a node is. Field names below say where its parts are.
enum class Role : std::uint8_t {
    /// `type`: the primitive the literal has.
    literal,
    /// `form`: how to read a type annotation node.
    annotation,
    /// A declaration or assignment: `name` / `annotation` / `value`, or the
    /// `names` / `values` list children (Lua). `assign`: binds an existing
    /// name unless the parent is `local_under`.
    binding,
    /// A parameter: `name` (empty: the node is the name) / `annotation` /
    /// `value` (a default); `optional` adds the first nullish type.
    parameter,
    /// `name` (absent: anonymous) / `parameters` / `result` / `body` /
    /// `type_parameters`; `modifier` marks a static method in a class body.
    function,
    /// `object` / `property`; `method`: a call through it passes the object
    /// as the first argument (Lua `a:b()`, and `self` in `function a:b()`).
    member,
    /// `callee` / `arguments`.
    call,
    /// `new C(...)`: `callee` / `arguments`.
    construct,
    /// `field` holds the operator; one of `operators` gives `type`.
    operator_,
    /// A structural object literal: children of type `field` with `key` /
    /// `value`; `shorthand` children name a variable (`{ a }`).
    record,
    /// A Lua table constructor: like `record`, but an open table by identity.
    table,
    /// `name` / `body` / `type_parameters`; `extends` is the node type of a
    /// base clause whose `value` (or first named child) names the base.
    class_,
    /// A class field: `name` / `annotation` / `value`; `modifier` = static.
    field,
    /// The value is the first named child.
    return_,
    /// The type of the first named child: parentheses, `x!`, Lua's lists.
    transparent,
    /// `e as T`: the last named child is the annotation.
    cast,
    /// `await e`.
    await_,
    /// An array literal: every named child is an element.
    array,
    /// `a[i]`: `object` holds the array.
    index,
    /// A name read.
    identifier,
    /// `this`: the enclosing class's instance.
    self,
    /// A block that opens a scope.
    scope,
    /// Declares the names under `name` (or the `names` child) with no known
    /// type: loop variables, catch parameters. Without it they would read
    /// as whatever an outer name of the same spelling is.
    declares,
};

enum class AnnotationForm : std::uint8_t {
    /// The first named child is the type (`type_annotation`).
    wrapper,
    /// The text names a primitive; an `opaque` name is unknown.
    primitive,
    /// The text names a nominal type; a type parameter in scope is unknown.
    named,
    /// `name` + `arguments` (the type arguments node).
    generic,
    /// The first named child is the element: `Array<T>`.
    array,
    /// Every named child is a member.
    union_,
    /// A literal type: a nullish name is that primitive, anything else unknown.
    literal,
};

enum class Style : std::uint8_t { typescript, lua, python };

// The plugin schema spells roles, forms and styles; these enums follow its
// name tables' order.
static_assert(plugin::type_role_names.size() == static_cast<std::size_t>(Role::declares) + 1);
static_assert(plugin::type_form_names.size() ==
              static_cast<std::size_t>(AnnotationForm::literal) + 1);
static_assert(plugin::type_style_names.size() == static_cast<std::size_t>(Style::python) + 1);

struct NodeRule {
    std::string node;
    Role role = Role::identifier;
    AnnotationForm form = AnnotationForm::wrapper;
    std::string type;
    std::string name;
    std::string annotation;
    std::string value;
    std::string names;
    std::string values;
    std::string local_under;
    std::string parameters;
    std::string result;
    std::string body;
    std::string type_parameters;
    std::string object;
    std::string property;
    std::string callee;
    std::string arguments;
    std::string field;
    std::string key;
    std::string shorthand;
    std::string extends;
    std::string modifier;
    std::vector<std::string> operators;
    bool assign = false;
    bool optional = false;
    bool method = false;

    friend bool operator==(const NodeRule&, const NodeRule&) = default;
};

/// `setmetatable(t, Class)`: the call returns an instance of the class named
/// by argument `argument` (1-based).
struct MetatableRule {
    std::string call;
    std::uint32_t argument = 2;

    friend bool operator==(const MetatableRule&, const MetatableRule&) = default;
};

struct TypeRules {
    Style style = Style::typescript;
    std::vector<NodeRule> nodes;
    std::vector<MetatableRule> metatables;
    /// Primitive names a member read looks through in a union (`undefined`).
    std::vector<std::string> nullish;
    /// Annotation names that carry no information (`any`): unknown.
    std::vector<std::string> opaque;
    std::string array_type;
    std::string promise_type;
    /// Annotation names that are primitives (Python `int`), not nominals.
    std::vector<std::string> primitives;
    /// `Optional[T]`: T or the first nullish type; `Union[A, B]`: A | B.
    std::string optional_type;
    std::string union_type;
    /// Classes declare every instance member: reading one a class and its
    /// bases lack is a diagnostic (TypeScript; not Python, not Lua).
    bool closed_classes = false;
    /// Members every instance has (`toString`): never a diagnostic.
    std::vector<std::string> object_members;
    /// A call passes exactly what the declaration takes (TypeScript, Python;
    /// not Lua, where a missing argument is nil): a count outside it is a
    /// diagnostic.
    bool strict_arity = false;

    friend bool operator==(const TypeRules&, const TypeRules&) = default;
};

/// The rules for `language_id`, or null: the language has no Tier 3. Every
/// language's rules are held as saved bytes (`save`) and become a TypeRules
/// the first time one is asked for, so a process pays for the languages it
/// extracts. Thread-safe; the pointer is valid for the process.
/// Throws `ConfigError` (seam types::builtin_type_rules) when a rule table
/// names one node type twice (one `annotation` row beside another is allowed).
const TypeRules* builtin_type_rules(std::string_view language_id);

/// `fingerprint` of the rules for `language_id` ("" when it has none), without
/// keeping them: what a language's extractor version hashes.
std::string builtin_type_fingerprint(std::string_view language_id);

/// How many languages' rules builtin_type_rules has built so far.
std::size_t builtin_type_rules_built();

/// Rules as bytes and back, losslessly: a few dozen bytes a row against the
/// ~700 of a NodeRule. `restore` throws InvariantError for bytes `save` did
/// not write.
std::string save(const TypeRules& rules);
TypeRules restore(std::string_view saved);

/// A plugin's compiled `types` table as rules. Throws `ConfigError` for a
/// role, form or style name this engine does not know.
TypeRules from_plugin(const plugin::TypeRuleTables& tables);

/// Every rule, as text: folded into the extractor version, so a rule change
/// invalidates cached facts.
std::string fingerprint(const TypeRules& rules);

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_RULES_HPP
