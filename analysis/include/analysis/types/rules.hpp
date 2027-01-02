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
#include <optional>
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
    /// `value` (a default); `optional` adds the first nullish type; `property`
    /// makes it a member of the class too, of that name.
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
    /// The type of the first named child, or of `value`, the only part read:
    /// parentheses, `x!`, Lua's lists, Swift `try x` and `id: x`.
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
    /// as whatever an outer name of the same spelling is. With
    /// `alternatives`, only where the node holds one of them (C's `#else`).
    /// With `present`, each name has the `present` child after it, not null
    /// (Swift `if let a = x`), in force in `body` or, without one, after it.
    declares,
    /// Statements in order; the value is the last one's, or that of one of
    /// `alternatives` (a `rescue`). `names`: a child type that gives none.
    sequence,
    /// The value is one of `alternatives`' (an `if`, a `case`, a ternary), or
    /// `value` where the first of them is absent (`a ?: b`).
    branch,
    /// `value` holds the selector; a bare name directly under a `names` child
    /// (a label) reads as a member of the selector's type: Java's `case RED:`
    /// over an enum.
    switch_,
    /// A C declarator around a name: `name` holds what it wraps, another
    /// declarator or the name. The name has the type the declaration gives,
    /// made an array of it with `form` `array` (`p[3]`), a function giving it
    /// with `parameters` (`p(int)`), the same otherwise (`*p`: a pointer reads
    /// as what it points to). `value`: the name's initial value. A `name` key
    /// that selects one selects the name inside.
    declarator,
    /// `Some(row)` in a match: its one other child has what the wrapper `callee` names
    /// hands on (TypeRules::wrappers); without `callee`, a tuple.
    pattern,
    /// `x?`: what the first named child hands on by the syntax `type` names.
    unwrap,
    /// A macro's call (`callee`), its `arguments` kept as tokens: expressions, where the macro
    /// is one that takes them (Rust's extract::rust_expression_macro).
    tokens,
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
    /// Like a wrapper, or the first nullish type (`Store?`).
    optional,
    /// No type (Rust's lifetime `'a`): among type arguments, or parameters, none.
    none,
};

enum class Style : std::uint8_t {
    typescript,
    lua,
    python,
    ruby,
    go,
    java,
    rust,
    csharp,
    kotlin,
    php,
    swift,
    c
};

/// Whether a type written among a class's members is a name of the whole class, methods and
/// all, wherever in it the type stands. Python's is one of the class's body alone.
constexpr bool classes_scope_types(Style style) noexcept {
    return style == Style::java || style == Style::csharp || style == Style::kotlin ||
           style == Style::swift;
}

/// Whether functions of one scope may share a name and be told apart by what they take.
constexpr bool overloads_functions(Style style) noexcept {
    return style == Style::java || style == Style::csharp || style == Style::kotlin ||
           style == Style::swift;
}

// The plugin schema spells roles, forms and styles; these enums follow its
// name tables' order.
static_assert(plugin::type_role_names.size() == static_cast<std::size_t>(Role::tokens) + 1);
static_assert(plugin::type_form_names.size() == static_cast<std::size_t>(AnnotationForm::none) + 1);
static_assert(plugin::type_style_names.size() == static_cast<std::size_t>(Style::c) + 1);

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
    /// The alternative that is the value only when it is not null-like.
    std::string present;
    /// The alternative that is the value only when it is null-like or false.
    std::string absent;
    std::vector<std::string> operators;
    std::vector<std::string> alternatives;
    bool assign = false;
    bool optional = false;
    bool method = false;
    /// The body sees no local name around it.
    bool isolated = false;
    /// An `identifier` that names a class or a constant.
    bool constant = false;
    /// A `class` whose methods run on whatever includes it.
    bool mixin = false;
    /// The names in it end with it.
    bool block = false;

    friend bool operator==(const NodeRule&, const NodeRule&) = default;
};

/// `setmetatable(t, Class)`: the call returns an instance of the class named
/// by argument `argument` (1-based).
struct MetatableRule {
    std::string call;
    std::uint32_t argument = 2;

    friend bool operator==(const MetatableRule&, const MetatableRule&) = default;
};

/// `attr_reader :store`: a method `store` reading the field `@store`.
struct AttributeRule {
    std::string call;
    std::string prefix;
    bool reads = false;
    bool writes = false;

    friend bool operator==(const AttributeRule&, const AttributeRule&) = default;
};

/// `Array` and its `append`: a call of one on a property writes the property.
struct MutatingRule {
    std::string type;
    std::vector<std::string> methods;

    friend bool operator==(const MutatingRule&, const MutatingRule&) = default;
};

/// What Go's `chan T` and `map[K]V` are called among types: words of the language, which nothing
/// else can be called. And how a value is taken of a channel, `<-ch` and `for x := range ch`.
inline constexpr std::string_view kGoChannel = "chan";
inline constexpr std::string_view kGoMap = "map";
inline constexpr std::string_view kGoReceive = "recv";
inline constexpr std::string_view kGoRange = "range";

/// Library types that hand on one of their arguments, and by what (docs/plugins/schema.md).
struct WrapperRule {
    /// What gives another of these types, of the same argument.
    struct Makes {
        std::string type;
        std::vector<std::string> by;

        friend bool operator==(const Makes&, const Makes&) = default;
    };

    std::vector<std::string> types;
    std::uint32_t argument = 1; // 1-based
    std::vector<std::string> gives;
    std::vector<std::string> keeps;
    std::vector<Makes> makes;
    std::vector<std::string> passes; // each an extract::PassedTo
    std::vector<std::string> wraps;
    bool through = false;

    friend bool operator==(const WrapperRule&, const WrapperRule&) = default;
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
    /// Members every instance has (`toString`): never a diagnostic.
    std::vector<std::string> object_members;
    /// What joins a nested type's name to its owner's; empty: a type is its
    /// own name alone.
    std::string nested_types;
    /// The method of a class that makes an instance of it (`new`).
    std::string constructor;
    /// `Point = Struct.new(:x)` declares a class.
    std::vector<std::string> class_factories;
    /// `private def find`: the definition, unchanged.
    std::vector<std::string> visibility_calls;
    /// Calls in a class body that give it an ancestor whose constants its
    /// methods see (Ruby `include`, `prepend`).
    std::vector<std::string> ancestor_calls;
    std::vector<AttributeRule> attributes;
    /// Calls that do not return (`raise`).
    std::vector<std::string> never;
    /// Members that return the object they are called on (`freeze`).
    std::vector<std::string> returns_receiver;
    /// Members whose block runs on another `self` (Ruby `instance_eval`).
    std::vector<std::string> rebinds_self;
    /// Calls whose block's `this` is an object of a library, which has no member a class
    /// here is asked for by a bare name (Kotlin `launch`): such a name is the class's. The type
    /// behind a colon, `launch:CoroutineScope`, where it has nothing a bare name could mean.
    std::vector<std::string> library_self;
    /// Names a block may use for its arguments without declaring them (Ruby `_1`,
    /// `it`): unbound, such a name is a value nothing here types, never a call.
    std::vector<std::string> implicit_parameters;
    /// The variable that is the instance (PHP `$this`).
    std::string self_name;
    /// Classes declare every instance member: reading one a class and its
    /// bases lack is a diagnostic (TypeScript; not Python, not Lua).
    bool closed_classes = false;
    /// A call passes exactly what the declaration takes (TypeScript, Python;
    /// not Lua, where a missing argument is nil): a count outside it is a
    /// diagnostic.
    bool strict_arity = false;
    /// A member a class of this file does not show may be in another file.
    bool open_classes = false;
    /// A name has a type only when every value given to it has that type.
    bool agreeing_writes = false;
    /// A bare name no local binds is a call on `self`.
    bool self_calls = false;
    /// `Repo.Create()` with `Repo` named nowhere in the file: a type of another.
    bool static_receivers = false;
    /// A class's methods read its fields and properties without `this`.
    bool bare_members = false;
    /// A property and a method may share a name (PHP).
    bool properties_apart = false;
    /// A doc comment's `@type {T}`, `@param {T} name` and `@returns {T}` say what an
    /// annotation would (JavaScript).
    bool doc_types = false;
    /// Value types and their methods that change the value in place.
    std::vector<MutatingRule> mutating;
    /// How a type is spelled in its own body (`Self`).
    std::string self_type;
    /// The plugin's, then those that `promise_type` and `array_type` say.
    std::vector<WrapperRule> wrappers;

    /// The row of the type `name` spells, by a path or not; null: it is none of them.
    const WrapperRule* wrapper(std::string_view name) const;
    /// Whether a method of that name makes a value of any of them.
    bool wraps(std::string_view method) const;

    /// The type `library_self` says for a block given to `callee`, empty where it says none;
    /// nullopt: `callee` is not listed.
    std::optional<std::string_view> library_block(std::string_view callee) const;

    friend bool operator==(const TypeRules&, const TypeRules&) = default;
};

/// Whether `language_id` has type rules (Tier 3). Loads no plugin.
bool has_builtin_type_rules(std::string_view language_id) noexcept;

/// The rules for `language_id`, or null: the language has no Tier 3. They come
/// with the language's plugin, loaded when one of its files is first extracted
/// (analysis/official_languages.hpp). Thread-safe; the pointer is valid for
/// the process. Throws PluginError when the plugin does not load.
const TypeRules* builtin_type_rules(std::string_view language_id);

/// A plugin's compiled `types` table as rules. Throws `ConfigError` for a
/// role, form or style name this engine does not know.
TypeRules from_plugin(const plugin::TypeRuleTables& tables);

/// Every rule, as text: folded into the extractor version, so a rule change
/// invalidates cached facts.
std::string fingerprint(const TypeRules& rules);

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_RULES_HPP
