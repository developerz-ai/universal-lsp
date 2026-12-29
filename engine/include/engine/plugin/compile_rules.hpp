// A plugin's tier tables compiled to native structs once, at load. Analysis
// reads these per node; Lua is consulted only through a `CallbackRef`, for the
// irregular cases a table cannot express (docs/plugins/authoring.md).
//
// Node types stay strings here: the engine does not know grammars. analysis/
// interns them to the grammar's symbol ids when it binds a plugin to a parser.
#ifndef ULSP_ENGINE_PLUGIN_COMPILE_RULES_HPP
#define ULSP_ENGINE_PLUGIN_COMPILE_RULES_HPP

#include "engine/plugin/definition_kinds.hpp"
#include "engine/plugin/elsewhere.hpp"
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

enum class ResolverKind : std::uint8_t { relative, rooted, module, callback };

inline constexpr std::array<std::string_view, 4> resolver_kind_names{"relative", "rooted", "module",
                                                                     "callback"};

/// What a `@literal.<kind>` capture says a string names.
/// From `autoload_root` on they are read of a project's settings, for `autoload` (AutoloadRules):
/// a directory below which constants are autoloaded, one that is not, a library the project
/// depends on, a word whose capitals are its own (`HTTP`). From `exported` on they say what the
/// names at the top of a module are (extract::says_of_a_module).
inline constexpr std::array<std::string_view, 12> literal_kind_names{
    "env_var",         "sql_table", "topic",   "event",    "css_class", "autoload_root",
    "autoload_ignore", "library",   "acronym", "exported", "assigned",  "declared"};

/// `extraction.keywords[].visibility` values; a rule stores the index.
inline constexpr std::array<std::string_view, 5> visibility_names{"public", "protected", "private",
                                                                  "internal", "package"};

/// `extraction.keywords[].modifiers[]` values; bit i of a rule's mask is name i.
inline constexpr std::array<std::string_view, 11> modifier_names{
    "static",  "async", "abstract", "const",   "export", "override",
    "virtual", "final", "readonly", "partial", "getter"};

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

/// `receivers.instance_separator` values: what specs are read with (index/method_side.hpp).
inline constexpr std::array<std::string_view, 1> instance_separator_names{"#"};

/// `receivers.unseen_names` values; the rules store the index.
inline constexpr std::array<std::string_view, 7> unseen_names_names{
    "candidates", "workspace", "linker", "module", "es_module", "package", "namespace"};

/// `receivers.foreign_names` values; the rules store the index.
inline constexpr std::array<std::string_view, 2> foreign_names_names{"linked", "global"};

/// `reopened.kinds[]` values: the kinds of a definition that others are declared in.
inline constexpr std::array<std::string_view, 5> reopened_kind_names{"module", "class", "struct",
                                                                     "interface", "enum"};

/// `reopened.apart_by[]` values; bit i of the mask is name i.
inline constexpr std::array<std::string_view, 2> apart_by_names{"method", "base"};

struct ImportResolver {
    ResolverKind kind{};
    std::string separator;               // module
    std::vector<std::string> roots;      // rooted, module; never empty for those
    std::vector<std::string> suffixes;   // empty: the spec as written
    std::optional<CallbackRef> callback; // set exactly when kind == callback
};

struct ImportRules {
    bool wildcard = false;
    std::vector<ImportResolver> resolvers;
};

/// Where a constant is found that no file requires (Ruby's Zeitwerk): in the file its name
/// spells, below a root. Paths are globs, `*` for any part of one name.
struct AutoloadRules {
    std::string suffix;             // of the files: ".rb"; empty: the language has no autoloader
    std::string application;        // a file; the directory it is below is a program of its own
    std::vector<std::string> parts; // files that make a directory a part of one: an engine
    std::vector<std::string> roots; // directories of an application or a part
    std::vector<std::string> load_path; // directories where a `require` looks: a rival, no proof
};

/// `ies` of several is `y` of one.
struct SingularEnding {
    std::string many;
    std::string one;
};

/// The calls by which a class says which others it holds (`@reference.association`).
struct AssociationRules {
    std::vector<std::string> models;      // the classes that have those calls
    std::vector<SingularEnding> singular; // the first that a name ends with
};

/// What a framework runs where other names are called: Active Job's `perform` for `perform_later`.
struct RunRule {
    std::string method;               // of a new instance of the class: `perform`
    std::vector<std::string> calls;   // what is called on the class, or on what holds it
    std::vector<std::string> through; // `set` of `Job.set(wait: 5).perform_later`: gives it back
    std::vector<std::string> given;   // what is called with instances: `perform_all_later(Job.new)`
    /// Other things have methods called so (`dispatch`): only a call that tells the class counts.
    bool common = false;
};

/// Classes on which a method of their instances is called: Action Mailer's.
struct ActionRules {
    std::vector<std::string> bases;   // the classes they are built on, whole
    std::vector<std::string> through; // `with` of `UserMailer.with(user: 1).welcome`
};

struct EntrypointRules {
    std::vector<std::string> files;
    std::vector<std::string> functions;
    /// The programs nothing starts without writing their file's name, by path or by a word in
    /// them (`__main__`). One with a `#!` line is one in every language.
    std::vector<std::string> named_files;
    std::vector<std::string> named_marks;
    /// The decorators that hand what they stand on to nobody.
    std::vector<std::string> private_decorators;
};

/// Which tests a framework gives what it loads to: those below its directory, those of the suite
/// (`test/`, `spec/`) it is in, or every one of the language.
enum class GivenTo : std::uint8_t { below, suite, all };

/// `tests.given[].to` values, in the order of GivenTo.
inline constexpr std::array<std::string_view, 3> given_to_names{"below", "suite", "all"};

/// What a test framework hands to tests that do not name it.
struct GivenRule {
    std::vector<std::string> files;
    std::vector<std::string> functions;
    GivenTo to{};
};

struct TestRules {
    /// The files a runner is given. Absent: the plugin does not say, and a path like `tests/`
    /// tells. Empty: no file of this language is one.
    std::optional<std::vector<std::string>> files;
    std::vector<GivenRule> given;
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

struct KeywordToken {
    std::string token;
    std::optional<std::uint8_t> visibility; // index into visibility_names
    Modifiers modifiers = 0;                // bit i: modifier_names[i]
};

/// P1.5: the spellings receiver typing reads off the source text.
struct ReceiverTable {
    std::uint8_t member_access = 0;           // bit i: member_access_names[i]
    std::uint8_t constructions = 0;           // bit i: construction_names[i]
    std::vector<std::string> constructors;    // names, or "@type"
    std::string instance_separator;           // of instance_separator_names; empty: none
    std::optional<std::uint8_t> declarations; // index into declaration_order_names
    bool implicit_self = false;
    bool directory_package = false;
    bool members_only = false;
    bool callable_fields = false;
    std::optional<std::uint8_t> unseen_names;  // index into unseen_names_names
    std::optional<std::uint8_t> foreign_names; // index into foreign_names_names
    std::vector<std::string> globals;
    std::string family; // empty: the language alone
    Elsewhere elsewhere;
};

/// Which definitions another file opens again.
struct ReopenedTable {
    std::vector<DefinitionKind> kinds; // of reopened_kind_names
    std::uint8_t apart_by = 0;         // bit i: apart_by_names[i]
    std::vector<std::string> package_files;
    bool nested_packages = true;
};

struct ExtractionTable {
    std::string qualifier = ".";
    std::string module_qualifier; // empty: `qualifier`
    std::string setter_suffix;
    std::vector<KeywordToken> keywords;
    std::vector<std::string> wrappers;
    std::vector<std::string> annotations;
    std::vector<std::string> provider_files;
    std::optional<std::uint8_t> name_visibility; // index into name_visibility_names
};

/// Tier 3 roles, annotation forms and hover styles, as plugin.lua spells
/// them; analysis/types/rules.hpp gives each its meaning, in this order.
inline constexpr std::array<std::string_view, 30> type_role_names{
    "literal", "annotation", "binding",     "parameter", "function", "member",
    "call",    "construct",  "operator",    "record",    "table",    "class",
    "field",   "return",     "transparent", "cast",      "await",    "array",
    "index",   "identifier", "self",        "scope",     "declares", "sequence",
    "branch",  "switch",     "declarator",  "pattern",   "unwrap",   "tokens"};

inline constexpr std::array<std::string_view, 9> type_form_names{
    "wrapper", "primitive", "named", "generic", "array", "union", "literal", "optional", "none"};

inline constexpr std::array<std::string_view, 12> type_style_names{
    "typescript", "lua",    "python", "ruby", "go",    "java",
    "rust",       "csharp", "kotlin", "php",  "swift", "c"};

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

/// A value type and its methods that change the value in place (Swift's
/// `Array` and `append`).
struct TypeMutatingRule {
    std::string type;
    std::vector<std::string> methods;
};

/// Library types that hand on a type argument (Rust's `Option` and `unwrap()`).
struct TypeWrapperRule {
    /// What makes another of these types, of the same argument.
    struct Makes {
        std::string type;
        std::vector<std::string> by;
    };

    std::vector<std::string> types;
    std::uint32_t argument = 1; // 1-based
    std::vector<std::string> gives;
    std::vector<std::string> keeps;
    std::vector<Makes> makes;
    std::vector<std::string> passes;
    std::vector<std::string> wraps;
    bool through = false;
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
    /// Calls whose block runs on a library's object (Kotlin `launch:CoroutineScope`).
    std::vector<std::string> library_self;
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
    bool doc_types = false;
    std::vector<TypeMutatingRule> mutating;
    /// How a type is spelled in its own body (`Self`).
    std::string self_type;
    std::vector<TypeWrapperRule> wrappers;
};

struct Rules {
    ExtractionTable extraction;
    ImportRules imports;
    AutoloadRules autoload;
    AssociationRules associations;
    std::vector<RunRule> runs;
    ActionRules actions;
    ReceiverTable receivers;
    ReopenedTable reopened;
    EntrypointRules entrypoints;
    TestRules tests;
    CompletionRules completion;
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
