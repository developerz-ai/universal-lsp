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

struct ExtractionTable {
    std::string qualifier = ".";
    std::vector<KeywordToken> keywords;
    std::vector<std::string> wrappers;
    std::optional<std::uint8_t> name_visibility; // index into name_visibility_names
};

struct Rules {
    ExtractionTable extraction;
    ScopeRules scopes;
    ImportRules imports;
    TestMarkerRules test_markers;
    EntrypointRules entrypoints;
    std::vector<FrameworkRules> frameworks;
    CompletionRules completion;
    std::vector<StringLiteralRule> string_literals;
};

/// Compiles the tier tables of a schema-validated plugin.lua `root`. Throws
/// `PluginError` (seam `source`) for what the schema cannot say: a resolver
/// whose `fn` does not match its kind, an argument index below 1, a keyword
/// that sets nothing.
Rules compile_rules(const Table& root, std::string_view source);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_COMPILE_RULES_HPP
