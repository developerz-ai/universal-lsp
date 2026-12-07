#include "engine/plugin/schema.hpp"

#include "engine/core/error.hpp"
#include "engine/plugin/compile_rules.hpp"
#include "engine/plugin/manifest.hpp"

#include <algorithm>
#include <array>

namespace ulsp::plugin {
namespace {

using enum FieldType;

constexpr std::string_view docs = "docs/plugins/schema.md";

// clang-format off
constexpr std::array rows = std::to_array<FieldSpec>({
    {"name", string, true, "Plugin name: lowercase letters, digits, `-` and `_`. Unique among loaded plugins.", {}},
    {"version", string, true, "The plugin's own version, `MAJOR.MINOR.PATCH`.", {}},
    {"engine", string, true, "Minimum engine version, `>=MAJOR.MINOR`. A plugin needing a newer engine refuses to load.", {}},
    {"description", string, false, "One line for `ulsp status` and `ulsp plugin check`.", {}},

    {"languages", list, true, "The languages this plugin serves; at least one.", {}},
    {"languages[]", record, false, "One language.", {}},
    {"languages[].id", string, true, "Language id, e.g. `lua` (the LSP `languageId`). Unique among loaded plugins.", {}},
    {"languages[].extensions", list, false, "File extensions with the dot, e.g. `.lua`. The longest match wins (`.d.ts` before `.ts`).", {}},
    {"languages[].extensions[]", string, false, "An extension.", {}},
    {"languages[].filenames", list, false, "Exact file names, e.g. `Makefile`.", {}},
    {"languages[].filenames[]", string, false, "A file name.", {}},
    {"languages[].shebangs", list, false, "Interpreter names for a `#!` first line; `lua` matches `#!/usr/bin/env lua5.4`.", {}},
    {"languages[].shebangs[]", string, false, "An interpreter name.", {}},

    {"grammar", record, true, "The tree-sitter grammar: exactly one of `official` or `path`.", {}},
    {"grammar.official", string, false, "Id of a grammar compiled into the engine (`ulsp status` lists them).", {}},
    {"grammar.path", string, false, "Community grammar library (`.so`/`.dylib`/`.dll`) relative to the plugin dir. Not loadable yet: the plugin is refused with a message saying so.", {}},
    {"grammar.symbol", string, false, "With `path`: the exported entry point, `tree_sitter_<name>`.", {}},
    {"grammar.abi", record, false, "With `path`: the tree-sitter ABI range the library was generated for.", {}},
    {"grammar.abi.min", integer, true, "Lowest ABI version.", {}},
    {"grammar.abi.max", integer, true, "Highest ABI version.", {}},

    {"queries", record, false, "Tree-sitter queries by kind (Zed/Helix capture names). Each value is a `.scm` path relative to the plugin dir, or inline query text.", {}},
    {"queries.tags", string, false, "Definitions and references (`@definition.*`, `@reference.*`, `@name`).", {}},
    {"queries.locals", string, false, "Scopes, local definitions and references (`@local.scope`, `@local.definition`, `@local.reference`).", {}},
    {"queries.highlights", string, false, "Syntax highlighting captures.", {}},
    {"queries.folds", string, false, "Folding ranges (`@fold`).", {}},
    {"queries.outline", string, false, "Document outline (`@item`, `@name`, `@context`).", {}},
    {"queries.injections", string, false, "Embedded languages (`@injection.content`, `@injection.language`).", {}},
    {"queries.textobjects", string, false, "Function/class/parameter text objects (`@function.outer`, ...).", {}},

    {"scopes", record, false, "Tier 2: lexical scopes and bindings by node type.", {}},
    {"scopes.scopes", list, false, "Node types that open a lexical scope.", {}},
    {"scopes.scopes[]", string, false, "A node type.", {}},
    {"scopes.definitions", list, false, "Node types that bind a name.", {}},
    {"scopes.definitions[]", record, false, "One binding form.", {}},
    {"scopes.definitions[].node", string, true, "The binding node type.", {}},
    {"scopes.definitions[].name", string, false, "Field holding the bound name; default `name`.", {}},
    {"scopes.definitions[].kind", string, true, "What the binding defines.", definition_kind_names},
    {"scopes.references", list, false, "Node types that are name references, usually `identifier`.", {}},
    {"scopes.references[]", string, false, "A node type.", {}},

    {"imports", record, false, "Tier 2: import forms and how a spec resolves to a file.", {}},
    {"imports.calls", list, false, "Callee names whose first string argument is an import spec, e.g. `require`.", {}},
    {"imports.calls[]", string, false, "A callee name.", {}},
    {"imports.nodes", list, false, "Node types holding an import spec in a string child, e.g. `import_statement`.", {}},
    {"imports.nodes[]", string, false, "A node type.", {}},
    {"imports.resolvers", list, false, "Tried in order; the first that names an existing file wins. None: imports stay unresolved.", {}},
    {"imports.resolvers[]", record, false, "One resolution rule.", {}},
    {"imports.resolvers[].kind", string, true, "`relative`: from the importing file's dir. `rooted`: from each of `roots`. `module`: `separator` becomes `/`, then `roots`. `callback`: `fn` decides.", resolver_kind_names},
    {"imports.resolvers[].separator", string, false, "`module`: the spec's path separator, e.g. `.`.", {}},
    {"imports.resolvers[].roots", list, false, "`rooted`/`module`: dirs relative to the workspace root; `\"\"` is the root. Default `{ \"\" }`.", {}},
    {"imports.resolvers[].roots[]", string, false, "A directory.", {}},
    {"imports.resolvers[].suffixes", list, false, "Candidates appended in order, e.g. `.lua`, `/init.lua`. Default: the spec as written.", {}},
    {"imports.resolvers[].suffixes[]", string, false, "A suffix.", {}},
    {"imports.resolvers[].fn", function, false, "`callback`: `fn(spec, importing_file)` returns a workspace-relative path, a list of paths, or nil.", {}},

    {"test_markers", record, false, "What makes a file or function a test.", {}},
    {"test_markers.files", list, false, "Globs over workspace-relative paths, e.g. `spec/**/*_spec.lua`.", {}},
    {"test_markers.files[]", string, false, "A glob.", {}},
    {"test_markers.calls", list, false, "Callee names that declare a test, e.g. `describe`, `it`.", {}},
    {"test_markers.calls[]", string, false, "A callee name.", {}},
    {"test_markers.function_prefixes", list, false, "Function name prefixes that mark a test, e.g. `test_`.", {}},
    {"test_markers.function_prefixes[]", string, false, "A prefix.", {}},
    {"test_markers.annotations", list, false, "Decorators/annotations that mark a test, e.g. `Test`.", {}},
    {"test_markers.annotations[]", string, false, "An annotation name.", {}},

    {"entrypoints", record, false, "Where execution starts: roots for dead-code and reachability answers.", {}},
    {"entrypoints.files", list, false, "Globs over workspace-relative paths, e.g. `bin/*`.", {}},
    {"entrypoints.files[]", string, false, "A glob.", {}},
    {"entrypoints.functions", list, false, "Function names that are entry points, e.g. `main`.", {}},
    {"entrypoints.functions[]", string, false, "A function name.", {}},

    {"frameworks", list, false, "Framework conventions that synthesize edges, e.g. route string to handler.", {}},
    {"frameworks[]", record, false, "One framework.", {}},
    {"frameworks[].name", string, true, "Framework name, e.g. `lapis`.", {}},
    {"frameworks[].detect", list, false, "File names at the workspace root that switch it on; empty: always on.", {}},
    {"frameworks[].detect[]", string, false, "A file name.", {}},
    {"frameworks[].routes", list, false, "Calls that register a route.", {}},
    {"frameworks[].routes[]", record, false, "One route-registering call.", {}},
    {"frameworks[].routes[].calls", list, true, "Callee names, e.g. `app:get`.", {}},
    {"frameworks[].routes[].calls[]", string, false, "A callee name.", {}},
    {"frameworks[].routes[].method", string, false, "HTTP method the call registers; default `ANY`.", {}},
    {"frameworks[].routes[].path_argument", integer, false, "1-based argument holding the route string; default 1.", {}},
    {"frameworks[].routes[].handler_argument", integer, false, "1-based argument holding the handler; default 2.", {}},

    {"completion", record, false, "Static completion sources.", {}},
    {"completion.keywords", list, false, "Language keywords.", {}},
    {"completion.keywords[]", string, false, "A keyword.", {}},
    {"completion.snippets", list, false, "Snippets in LSP snippet syntax (`$1`, `${2:name}`, `$0`).", {}},
    {"completion.snippets[]", record, false, "One snippet.", {}},
    {"completion.snippets[].label", string, true, "What the completion list shows.", {}},
    {"completion.snippets[].body", string, true, "The inserted text.", {}},
    {"completion.snippets[].detail", string, false, "One line of description.", {}},

    {"string_literals", list, false, "String arguments worth linking across files and languages (`mentions` edges).", {}},
    {"string_literals[]", record, false, "One literal source.", {}},
    {"string_literals[].kind", string, true, "What the string names.", literal_kind_names},
    {"string_literals[].calls", list, true, "Callee names, e.g. `os.getenv`.", {}},
    {"string_literals[].calls[]", string, false, "A callee name.", {}},
    {"string_literals[].argument", integer, false, "1-based argument holding the string; default 1.", {}},
});
// clang-format on

const FieldSpec* spec_for(std::string_view path) {
    const auto* it = std::find_if(rows.begin(), rows.end(),
                                  [&](const FieldSpec& row) { return row.path == path; });
    return it == rows.end() ? nullptr : &*it;
}

std::string join(std::string_view parent, std::string_view key) {
    return parent.empty() ? std::string(key) : std::string(parent) + "." + std::string(key);
}

/// Direct record children of `parent`: "a.b" for "a", "a[].b" for "a[]".
std::vector<const FieldSpec*> children(std::string_view parent) {
    std::vector<const FieldSpec*> out;
    const std::string prefix = parent.empty() ? "" : std::string(parent) + ".";
    for (const FieldSpec& row : rows) {
        if (!row.path.starts_with(prefix) || row.path.size() == prefix.size()) {
            continue;
        }
        const std::string_view rest = row.path.substr(prefix.size());
        if (rest.find_first_of(".[") == std::string_view::npos) {
            out.push_back(&row);
        }
    }
    return out;
}

std::string_view expected(const FieldSpec& spec) {
    switch (spec.type) {
    case string:
        return "a string";
    case integer:
        return "a whole number";
    case boolean:
        return "true or false";
    case function:
        return "a function";
    case list:
        return "a list";
    case record:
        return "a table of named keys";
    }
    return "?";
}

std::string example(const FieldSpec& spec) {
    switch (spec.type) {
    case string:
        return "\"text\"";
    case integer:
        return "1";
    case boolean:
        return "true";
    case function:
        return "function(...) ... end";
    case list: {
        const FieldSpec* item = spec_for(std::string(spec.path) + "[]");
        return item != nullptr && item->type == record ? "{ { ... } }" : "{ \"a\", \"b\" }";
    }
    case record:
        return "{ key = value }";
    }
    return "?";
}

std::string got(const Tree& node) {
    struct Name {
        std::string operator()(bool /*v*/) const { return "a boolean"; }

        std::string operator()(std::int64_t /*v*/) const { return "a whole number"; }

        std::string operator()(double /*v*/) const { return "a number with a fraction"; }

        std::string operator()(const std::string& v) const { return "the string \"" + v + "\""; }

        std::string operator()(FunctionSlot /*v*/) const { return "a function"; }

        std::string operator()(const Table& v) const {
            if (!v.keys.empty() && !v.items.empty()) {
                return "a table mixing named keys and list items";
            }
            return v.keys.empty() ? "a list" : "a table of named keys";
        }
    };

    return std::visit(Name{}, node.value);
}

class Validator {
public:
    explicit Validator(std::string_view source) : source_(source) {}

    void check_record(const Table& table, std::string_view spec_path,
                      const std::string& key) const {
        for (std::size_t i = 0; i < table.keys.size(); ++i) {
            const std::string child = join(spec_path, table.keys[i]);
            const std::string shown = join(key, table.keys[i]);
            const FieldSpec* spec = spec_for(child);
            if (spec == nullptr) {
                std::string known;
                for (const FieldSpec* row : children(spec_path)) {
                    known += (known.empty() ? "" : ", ") + std::string(last(row->path));
                }
                fail_at(source_, shown, "is not a known key",
                        "use one of: " + known + " (" + std::string(docs) + ")");
            }
            check_node(table.values[i], *spec, shown);
        }
        for (const FieldSpec* row : children(spec_path)) {
            if (row->required && table.find(last(row->path)) == nullptr) {
                fail_at(source_, join(key, last(row->path)), "is required but missing",
                        "add it — " + std::string(row->summary) + " (" + std::string(docs) + ")");
            }
        }
    }

private:
    static std::string_view last(std::string_view path) {
        const auto dot = path.rfind('.');
        return dot == std::string_view::npos ? path : path.substr(dot + 1);
    }

    void check_node(const Tree& value, const FieldSpec& spec, const std::string& key) const {
        const auto* table = std::get_if<Table>(&value.value);
        const bool ok = [&] {
            switch (spec.type) {
            case string:
                return std::holds_alternative<std::string>(value.value);
            case integer:
                return std::holds_alternative<std::int64_t>(value.value);
            case boolean:
                return std::holds_alternative<bool>(value.value);
            case function:
                return std::holds_alternative<FunctionSlot>(value.value);
            case list:
                return table != nullptr && table->keys.empty();
            case record:
                return table != nullptr && table->items.empty();
            }
            return false;
        }();
        if (!ok) {
            fail_at(source_, key, "must be " + std::string(expected(spec)) + ", got " + got(value),
                    "write " + std::string(expected(spec)) + ", e.g. " + example(spec) + " (" +
                        std::string(docs) + ")");
        }
        if (!spec.choices.empty()) {
            const auto& text = std::get<std::string>(value.value);
            if (std::find(spec.choices.begin(), spec.choices.end(), text) == spec.choices.end()) {
                std::string allowed;
                for (const std::string_view c : spec.choices) {
                    allowed += (allowed.empty() ? "" : ", ") + std::string(c);
                }
                fail_at(source_, key, "is \"" + text + "\", not a known value",
                        "use one of: " + allowed);
            }
        }
        if (spec.type == list && table != nullptr) {
            const FieldSpec* item = spec_for(std::string(spec.path) + "[]");
            for (std::size_t i = 0; i < table->items.size(); ++i) {
                check_node(table->items[i], *item, key + "[" + std::to_string(i + 1) + "]");
            }
        } else if (spec.type == record && table != nullptr) {
            check_record(*table, spec.path, key);
        }
    }

    std::string_view source_;
};

std::string type_text(const FieldSpec& spec) {
    if (spec.type == list) {
        const FieldSpec* item = spec_for(std::string(spec.path) + "[]");
        return "list of " + (item == nullptr ? std::string("?") : type_text(*item));
    }
    if (!spec.choices.empty()) {
        std::string out = "string: one of";
        for (const std::string_view c : spec.choices) {
            out += (c == spec.choices.front() ? " `" : ", `") + std::string(c) + "`";
        }
        return out;
    }
    switch (spec.type) {
    case string:
        return "string";
    case integer:
        return "integer";
    case boolean:
        return "boolean";
    case function:
        return "function";
    case list:
    case record:
        return "table";
    }
    return "?";
}

/// A Markdown table padded the way the repo's formatter (biome) writes one, so
/// the generated file passes the docs format check unchanged.
std::string markdown_table(const std::vector<const FieldSpec*>& specs) {
    std::vector<std::array<std::string, 4>> cells{{"Key", "Type", "Required", "Meaning"}};
    for (const FieldSpec* spec : specs) {
        cells.push_back({"`" + std::string(spec->path) + "`", type_text(*spec),
                         spec->required ? "yes" : "no", std::string(spec->summary)});
    }
    std::array<std::size_t, 4> width{};
    for (const auto& row : cells) {
        for (std::size_t c = 0; c < width.size(); ++c) {
            width[c] = std::max(width[c], row[c].size());
        }
    }
    const auto line = [&](const std::array<std::string, 4>& row) {
        std::string out = "|";
        for (std::size_t c = 0; c < width.size(); ++c) {
            out += " " + row[c] + std::string(width[c] - row[c].size(), ' ') + " |";
        }
        return out + "\n";
    };
    std::string out = line(cells[0]);
    out += "|";
    for (const std::size_t w : width) {
        out += " " + std::string(w, '-') + " |";
    }
    out += "\n";
    for (std::size_t r = 1; r < cells.size(); ++r) {
        out += line(cells[r]);
    }
    return out;
}

} // namespace

const Tree* Table::find(std::string_view key) const noexcept {
    const auto it = std::lower_bound(keys.begin(), keys.end(), key);
    return it == keys.end() || *it != key ? nullptr
                                          : &values[static_cast<std::size_t>(it - keys.begin())];
}

std::span<const FieldSpec> schema() {
    return rows;
}

void fail_at(std::string_view source, std::string_view key, const std::string& problem,
             const std::string& fix) {
    throw core::PluginError(std::string(source), "key '" + std::string(key) + "' " + problem, fix);
}

void validate(const Tree& root, std::string_view source) {
    const auto* table = std::get_if<Table>(&root.value);
    if (table == nullptr || !table->items.empty()) {
        throw core::PluginError(std::string(source), "plugin.lua must return a table of named keys",
                                "end plugin.lua with `return { name = ..., ... }` (" +
                                    std::string(docs) + ")");
    }
    Validator(source).check_record(*table, "", "");
}

std::string render_schema_markdown() {
    std::string out =
        "<!-- Generated from engine/src/plugin/schema.cpp. Do not edit: "
        "ULSP_REGENERATE=1 ctest --preset dev -R engine_plugin_schema_doc rewrites it. -->\n\n"
        "# Plugin manifest schema\n\n"
        "`plugin.lua` returns one table. Every key below is checked when the plugin loads: an "
        "unknown key, a wrong type or a missing required key refuses the plugin with an error "
        "naming the key and the fix. `[]` means \"each item of the list\". \"Required\" is "
        "relative to the enclosing table. How to use each tier: "
        "[authoring.md](authoring.md).\n";
    out += "\n## Top level\n\n" + markdown_table(children(""));
    for (const FieldSpec* top : children("")) {
        if (top->type != list && top->type != record) {
            continue;
        }
        std::vector<const FieldSpec*> section;
        for (const FieldSpec& row : rows) {
            const std::string_view rest =
                row.path.substr(std::min(row.path.size(), top->path.size()));
            const bool inside = row.path.starts_with(top->path) && !rest.empty() &&
                                (rest[0] == '.' || rest[0] == '[');
            // A scalar item row only repeats what its list row already says.
            if (inside && !(row.path.ends_with("[]") && row.type != record)) {
                section.push_back(&row);
            }
        }
        out += "\n## `" + std::string(top->path) + "`\n\n" + std::string(top->summary) + "\n\n" +
               markdown_table(section);
    }
    return out;
}

const Table* table_at(const Table& table, std::string_view key) {
    const Tree* v = table.find(key);
    if (v == nullptr) {
        return nullptr;
    }
    const auto* t = std::get_if<Table>(&v->value);
    if (t == nullptr) {
        throw core::InvariantError("plugin::table_at", "key '" + std::string(key) + "' is no table",
                                   "the schema row for this key must say list or record");
    }
    return t;
}

const std::string* string_at(const Table& table, std::string_view key) {
    const Tree* v = table.find(key);
    if (v == nullptr) {
        return nullptr;
    }
    const auto* s = std::get_if<std::string>(&v->value);
    if (s == nullptr) {
        throw core::InvariantError("plugin::string_at",
                                   "key '" + std::string(key) + "' is no string",
                                   "the schema row for this key must say string");
    }
    return s;
}

std::optional<std::int64_t> integer_at(const Table& table, std::string_view key) {
    const Tree* v = table.find(key);
    if (v == nullptr) {
        return std::nullopt;
    }
    const auto* i = std::get_if<std::int64_t>(&v->value);
    if (i == nullptr) {
        throw core::InvariantError("plugin::integer_at",
                                   "key '" + std::string(key) + "' is no integer",
                                   "the schema row for this key must say integer");
    }
    return *i;
}

std::optional<FunctionSlot> function_at(const Table& table, std::string_view key) {
    const Tree* v = table.find(key);
    if (v == nullptr) {
        return std::nullopt;
    }
    const auto* f = std::get_if<FunctionSlot>(&v->value);
    if (f == nullptr) {
        throw core::InvariantError("plugin::function_at",
                                   "key '" + std::string(key) + "' is no function",
                                   "the schema row for this key must say function");
    }
    return *f;
}

std::vector<std::string> strings_at(const Table& table, std::string_view key) {
    std::vector<std::string> out;
    if (const Table* list = table_at(table, key)) {
        for (const Tree& item : list->items) {
            out.push_back(std::get<std::string>(item.value));
        }
    }
    return out;
}

std::vector<const Table*> tables_at(const Table& table, std::string_view key) {
    std::vector<const Table*> out;
    if (const Table* list = table_at(table, key)) {
        for (const Tree& item : list->items) {
            out.push_back(&std::get<Table>(item.value));
        }
    }
    return out;
}

} // namespace ulsp::plugin
