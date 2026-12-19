// A plugin's tier tables compiled to native structs once, at load. Analysis
// reads these per node; Lua is consulted only through a `CallbackRef`, for the
// irregular cases a table cannot express (docs/plugins/authoring.md).
//
// Node types stay strings here: the engine does not know grammars. analysis/
// interns them to the grammar's symbol ids when it binds a plugin to a parser.
#ifndef ULSP_ENGINE_PLUGIN_COMPILE_RULES_HPP
#define ULSP_ENGINE_PLUGIN_COMPILE_RULES_HPP

#include "engine/plugin/schema.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::plugin {

/// A Lua function of one plugin, by slot; call it through `Registry::call`.
struct CallbackRef {
    std::uint32_t slot = 0;
};

enum class DefinitionKind : std::uint8_t {
    module,
    namespace_,
    class_,
    struct_,
    interface,
    trait,
    enum_,
    enum_member,
    function,
    method,
    field,
    property,
    constant,
    variable,
    type_alias,
};

/// Spelled as plugin.lua writes them, in `DefinitionKind` order.
inline constexpr std::array<std::string_view, 15> definition_kind_names{
    "module", "namespace", "class",       "struct",   "interface",
    "trait",  "enum",      "enum_member", "function", "method",
    "field",  "property",  "constant",    "variable", "type_alias"};

enum class ResolverKind : std::uint8_t { relative, rooted, module, callback };

inline constexpr std::array<std::string_view, 4> resolver_kind_names{"relative", "rooted", "module",
                                                                     "callback"};

enum class LiteralKind : std::uint8_t { route, env_var, sql_table, topic, event, css_class };

inline constexpr std::array<std::string_view, 6> literal_kind_names{
    "route", "env_var", "sql_table", "topic", "event", "css_class"};

/// `extraction.keywords[].visibility` values; a rule stores the index.
inline constexpr std::array<std::string_view, 4> visibility_names{"public", "protected", "private",
                                                                  "internal"};

/// `extraction.keywords[].modifiers[]` values; bit i of a rule's mask is name i.
inline constexpr std::array<std::string_view, 9> modifier_names{
    "static", "async", "abstract", "const", "export", "override", "virtual", "final", "readonly"};

/// `extraction.name_visibility` values; the rules store the index.
inline constexpr std::array<std::string_view, 2> name_visibility_names{"capitalized_is_public",
                                                                       "underscore_is_private"};

/// `receivers.member_access[]` values; bit i of the mask is name i.
inline constexpr std::array<std::string_view, 2> member_access_names{"arrow", "colon"};

/// `receivers.constructions[]` values; bit i of the mask is name i.
inline constexpr std::array<std::string_view, 4> construction_names{
    "type_call", "literal", "any_case_literal", "new_method"};

/// `receivers.declarations` values; the rules store the index.
inline constexpr std::array<std::string_view, 2> declaration_order_names{"type_name", "name_type"};

/// `receivers.unseen_names` values; the rules store the index.
inline constexpr std::array<std::string_view, 7> unseen_names_names{
    "candidates", "workspace", "linker", "module", "es_module", "package", "namespace"};

struct DefinitionRule {
    std::string node;
    std::string name_field; // "name" unless the plugin says otherwise
    DefinitionKind kind{};
};

struct ScopeRules {
    std::vector<std::string> scope_nodes;
    std::vector<DefinitionRule> definitions;
    std::vector<std::string> reference_nodes;
};

struct ImportResolver {
    ResolverKind kind{};
    std::string separator;               // module
    std::vector<std::string> roots;      // rooted, module; never empty for those
    std::vector<std::string> suffixes;   // empty: the spec as written
    std::optional<CallbackRef> callback; // set exactly when kind == callback
};

struct ImportRules {
    std::vector<std::string> calls;
    std::vector<std::string> nodes;
    bool wildcard = false;
    std::vector<ImportResolver> resolvers;
};

struct TestMarkerRules {
    std::vector<std::string> files;
    std::vector<std::string> calls;
    std::vector<std::string> function_prefixes;
    std::vector<std::string> annotations;
};

struct EntrypointRules {
    std::vector<std::string> files;
    std::vector<std::string> functions;
};

struct RouteRule {
    std::vector<std::string> calls;
    std::string method;              // "ANY" unless the plugin says otherwise
    std::uint32_t path_argument = 1; // 1-based
    std::uint32_t handler_argument = 2;
};

struct FrameworkRules {
    std::string name;
    std::vector<std::string> detect;
    std::vector<RouteRule> routes;
};

struct Snippet {
    std::string label;
    std::string body;
    std::string detail;
};

struct CompletionRules {
    std::vector<std::string> keywords;
    std::vector<Snippet> snippets;
};

struct StringLiteralRule {
    LiteralKind kind{};
    std::vector<std::string> calls;
    std::uint32_t argument = 1; // 1-based
};

struct KeywordToken {
    std::string token;
    std::optional<std::uint8_t> visibility; // index into visibility_names
    std::uint16_t modifiers = 0;            // bit i: modifier_names[i]
};

/// P1.5: the spellings receiver typing reads off the source text.
struct ReceiverTable {
    std::uint8_t member_access = 0;           // bit i: member_access_names[i]
    std::uint8_t constructions = 0;           // bit i: construction_names[i]
    std::optional<std::uint8_t> declarations; // index into declaration_order_names
    bool implicit_self = false;
    bool directory_package = false;
    bool members_only = false;
    std::optional<std::uint8_t> unseen_names; // index into unseen_names_names
};

struct ExtractionTable {
    std::string qualifier = ".";
    std::string setter_suffix;
    std::vector<KeywordToken> keywords;
    std::vector<std::string> wrappers;
    std::optional<std::uint8_t> name_visibility; // index into name_visibility_names
};

/// Tier 3 roles, annotation forms and hover styles, as plugin.lua spells
/// them; analysis/types/rules.hpp gives each its meaning, in this order.
inline constexpr std::array<std::string_view, 25> type_role_names{
    "literal",     "annotation", "binding",  "parameter", "function", "member",     "call",
    "construct",   "operator",   "record",   "table",     "class",    "field",      "return",
    "transparent", "cast",       "await",    "array",     "index",    "identifier", "self",
    "scope",       "declares",   "sequence", "branch"};

inline constexpr std::array<std::string_view, 8> type_form_names{
    "wrapper", "primitive", "named", "generic", "array", "union", "literal", "optional"};

inline constexpr std::array<std::string_view, 10> type_style_names{
    "typescript", "lua", "python", "ruby", "go", "java", "rust", "csharp", "kotlin", "php"};

/// One `types.nodes[]` row, as written; empty strings are absent keys.
struct TypeNodeRule {
    std::string node;
    std::string role;
    std::string form;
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
    std::string present;
    std::string absent;
    std::vector<std::string> operators;
    std::vector<std::string> alternatives;
    bool assign = false;
    bool optional = false;
    bool method = false;
    bool isolated = false;
    bool constant = false;
    bool mixin = false;
    /// The names in it end with it.
    bool block = false;
};

struct TypeMetatableRule {
    std::string call;
    std::uint32_t argument = 2; // 1-based
};

struct TypeAttributeRule {
    std::string call;
    std::string prefix;
    bool reads = false;
    bool writes = false;
};

struct TypeRuleTables {
    std::string style;
    std::vector<TypeNodeRule> nodes;
    std::vector<TypeMetatableRule> metatables;
    std::vector<std::string> nullish;
    std::vector<std::string> opaque;
    std::string array_type;
    std::string promise_type;
    std::vector<std::string> primitives;
    std::string optional_type;
    std::string union_type;
    std::vector<std::string> object_members;
    std::string nested_types;
    std::string constructor;
    std::vector<std::string> class_factories;
    std::vector<std::string> visibility_calls;
    std::vector<std::string> ancestor_calls;
    std::vector<TypeAttributeRule> attributes;
    std::vector<std::string> never;
    std::vector<std::string> returns_receiver;
    /// Members whose block runs on another `self` (Ruby `instance_eval`).
    std::vector<std::string> rebinds_self;
    std::vector<std::string> implicit_parameters;
    std::string self_name;
    bool closed_classes = false;
    bool strict_arity = false;
    bool open_classes = false;
    bool agreeing_writes = false;
    bool self_calls = false;
    /// `Repo.Create()` with `Repo` named nowhere in the file: a type of another.
    bool static_receivers = false;
    /// A class's methods read its fields and properties without `this`.
    bool bare_members = false;
    bool properties_apart = false;
};

struct Rules {
    ExtractionTable extraction;
    ScopeRules scopes;
    ImportRules imports;
    ReceiverTable receivers;
    TestMarkerRules test_markers;
    EntrypointRules entrypoints;
    std::vector<FrameworkRules> frameworks;
    CompletionRules completion;
    std::vector<StringLiteralRule> string_literals;
    /// Absent: the language has no Tier 3.
    std::optional<TypeRuleTables> types;
};

/// Compiles the tier tables of a schema-validated plugin.lua `root`. Throws
/// `PluginError` (seam `source`) for what the schema cannot say: a resolver
/// whose `fn` does not match its kind, an argument index below 1, a keyword
/// that sets nothing, a type rule naming one node type twice (one
/// `annotation` row beside another is allowed).
Rules compile_rules(const Table& root, std::string_view source);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_COMPILE_RULES_HPP
