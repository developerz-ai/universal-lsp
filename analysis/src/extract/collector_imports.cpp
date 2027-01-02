// The import rows of a file: one for each module a statement names, its spec and bound names
// gathered from every match on it.
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "collector.hpp"
#include "def_attributes.hpp"
#include "import_scopes.hpp"
#include "interner.hpp"
#include "lua_handed.hpp"
#include "rust_attributes.hpp"
#include "scala_imports.hpp"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

/// `function ` or `const ` for a PHP clause that imports one, empty for a class. The
/// word stands once, before every clause of the statement.
std::string php_use_kind(TSNode clause) {
    const auto word = [](TSNode node) {
        constexpr std::string_view field = "type";
        const auto type = parse::field(node, field);
        return ts_node_is_null(type) ? std::string{} : std::string(ts_node_type(type)) + " ";
    };
    if (auto own = word(clause); !own.empty()) {
        return own;
    }
    auto statement = parse::parent_of(clause);
    const bool group = std::string_view(ts_node_type(statement)) == "namespace_use_group";
    statement = group ? parse::parent_of(statement) : statement;
    auto kind = word(statement);
    return kind.empty() && !group ? word(ts_node_named_child(statement, 0)) : kind;
}

/// What joins `prefix` to the brace of the group `source` is in: the tokens
/// between them, comments left out. Empty with no brace.
std::string group_joint(std::string_view text, TSNode prefix, TSNode source) {
    const auto end = ts_node_end_byte(prefix);
    const auto brace = [](TSNode node) {
        const auto first = ts_node_child(node, 0);
        return std::string_view(ts_node_type(node)) == "{" ||
               (!ts_node_is_null(first) && std::string_view(ts_node_type(first)) == "{");
    };
    auto around = parse::parent_of(source);
    while (!ts_node_is_null(around) && ts_node_start_byte(around) >= end) {
        around = parse::parent_of(around);
    }
    std::string joint;
    for (const TSNode child : parse::children(around)) {
        if (ts_node_start_byte(child) < end || ts_node_is_extra(child)) {
            continue;
        }
        if (brace(child)) {
            return joint;
        }
        if (ts_node_end_byte(child) > ts_node_start_byte(source)) {
            break;
        }
        joint += parse::node_text(child, text);
    }
    return {};
}

/// One row of `import a.b.{C, D => E}`, which stands for all its columns.
void add_scala_import(Imports& im, Interner& intern, const ScalaImport& import, TSNode statement,
                      Span visible) {
    im.spec.push_back(intern(import.spec));
    im.range.push_back(range_of(statement));
    im.reexport.push_back(0);
    im.project_wide.push_back(0);
    im.conditional.push_back(0);
    im.restriction.emplace_back();
    im.visible.push_back(visible);
    im.first_bound.push_back(static_cast<std::uint32_t>(im.bound_names.size()));
    im.bound_count.push_back(import.name.empty() ? 0 : 1);
    if (!import.name.empty()) {
        im.bound_names.push_back(intern(import.name));
        im.exported_names.emplace_back();
        im.bound_visible.push_back(visible);
    }
}

} // namespace

// `Shop.{Item, Price}`, `Acme\Shapes\{Circle}`: the prefix every clause of a
// group shares, joined to each as the tokens before the brace join them.
// `__DIR__ . '/x.php'` has no brace: the source follows as it is.
std::string Collector::import_spec(TSNode prefix, TSNode source) const {
    std::string spec(unquote(parse::node_text(source, source_)));
    if (ts_node_is_null(prefix)) {
        return spec;
    }
    return std::string(parse::node_text(prefix, source_)) + group_joint(source_, prefix, source) +
           spec;
}

bool Collector::exports_own(TSNode statement) {
    const std::string_view type = ts_node_type(statement);
    return type == "assignment_expression" || type == "return_statement" ||
           (type == "export_statement" && ts_node_is_null(parse::field(statement, "source")));
}

/// `export { make, make as open };`: no import. What it bound from `first` on are names
/// other files know the module's own by, and those it imports. `module.exports = new Till()`
/// says what it makes, and the `return Till` that a file of Lua ends with what `require` gives.
void Collector::exported_aliases(FileFacts& f, TSNode statement, std::uint32_t first) {
    auto& im = f.imports;
    const auto at = range_of(statement).bytes;
    auto around = parse::parent_of(statement);
    if (parse::type_of(around) == "expression_statement") {
        around = parse::parent_of(around);
    }
    const bool top = parse::type_of(around) == "program" || parse::type_of(around) == "chunk";
    const bool lua = parse::type_of(statement) == "return_statement";
    for (auto k = first; top && k < im.bound_names.size(); ++k) {
        if (lua && !(returns_one(around, source_) &&
                     returns_declared(around, f.str(im.exported_names[k]), source_))) {
            continue;
        }
        f.namespace_aliases.edit().name.push_back(im.bound_names[k]);
        f.namespace_aliases.edit().target.push_back(im.exported_names[k]);
        f.namespace_aliases.edit().statement.push_back(at);
        f.namespace_aliases.edit().scope.push_back(at);
        f.namespace_aliases.edit().scope_kind.push_back(CppScope::file);
    }
    im.bound_names.resize(first);
    im.exported_names.resize(first);
}

/// Whether `statement` is ECMAScript's `import d from "bun"`.
static bool takes_default(TSNode statement) {
    const auto clause = ts_node_named_child(statement, 0);
    const auto first = ts_node_is_null(clause) ? clause : ts_node_named_child(clause, 0);
    return !ts_node_is_null(first) && std::string_view(ts_node_type(clause)) == "import_clause" &&
           std::string_view(ts_node_type(first)) == "identifier";
}

/// Whether `source` is what an `import("bun")` is given.
static bool loads(TSNode source) {
    using parse::type_of;
    if (type_of(source) == "string_fragment") {
        source = parse::parent_of(source);
    }
    // One statement may have thousands of sources: only what stands in a call is asked on.
    if ((type_of(source) != "string" && type_of(source) != "template_string") ||
        type_of(parse::parent_of(source)) != "arguments") {
        return false;
    }
    const auto call = parse::parent_of(parse::parent_of(source));
    return type_of(call) == "call_expression" && type_of(ts_node_child(call, 0)) == "import";
}

/// The child of `statement` that `node` is, or is in.
static TSNode child_around(TSNode statement, TSNode node) {
    for (auto up = parse::parent_of(node); !ts_node_is_null(up) && !ts_node_eq(up, statement);
         up = parse::parent_of(up)) {
        node = up;
    }
    return node;
}

// `import a, b`, `const a = require("a"), b = require("b")`: each module stands in a part of the
// statement, and gets a row of its own with the names of that part. In every other the row is about
// the whole: what one part has several of are pieces of one string, `"a/#{b}/c"`. Which node the
// part is, the query says (@import.part), else it is the child of the statement.
void Collector::part_imports() {
    const auto statement_of = [](const RawImportPiece& p) { return span_key(p.statement); };
    std::ranges::stable_sort(imports_, {}, statement_of);
    for (std::size_t i = 0; i < imports_.size();) {
        const auto from = i;
        TSNode first{}; // of its sources
        bool several = false;
        for (; i < imports_.size() && statement_of(imports_[i]) == statement_of(imports_[from]);
             ++i) {
            const auto& p = imports_[i];
            first = ts_node_is_null(first) ? p.of : first;
            several = several || (!ts_node_is_null(p.of) && !ts_node_eq(p.of, first));
        }
        const auto pieces = std::span(imports_).subspan(from, i - from);
        for (auto& p : pieces) {
            if (several && ts_node_is_null(p.part)) {
                p.part = child_around(p.statement, ts_node_is_null(p.of) ? first : p.of);
            }
        }
        if (several) {
            std::ranges::stable_sort(
                pieces, {}, [](const RawImportPiece& p) { return ts_node_start_byte(p.part); });
        }
        if (!several || ts_node_eq(pieces.front().part, pieces.back().part)) {
            for (auto& p : pieces) {
                p.part = p.statement;
            }
        }
    }
}

/// `app.till` of Python's `import app . till`, whose line may end at a dot too.
static std::string without_blanks(std::string_view dotted) {
    std::string out(dotted);
    std::erase_if(out, [](char c) {
        return std::string_view(" \t\\\r\n").find(c) != std::string_view::npos;
    });
    return out;
}

void Collector::add_imports(FileFacts& f, Interner& intern) {
    PythonDeclarations python(source_);
    ScalaImports scala(f, source_);
    part_imports();
    const auto row_of = [](const RawImportPiece& p) {
        return std::pair(span_key(p.statement), span_key(p.part));
    };
    for (std::size_t i = 0; i < imports_.size();) {
        const auto key = row_of(imports_[i]);
        std::string spec;
        bool reexport = false;
        bool project = false;
        bool wildcard = false;
        bool angled = false;
        bool called = false;
        bool relative = false;
        bool beside = false; // a name stands in no part: the statement is what names this one
        const auto first = static_cast<std::uint32_t>(f.imports.bound_names.size());
        std::pmr::unordered_set<std::uint64_t> seen(scratch_);
        for (; i < imports_.size() && row_of(imports_[i]) == key; ++i) {
            const auto& p = imports_[i];
            reexport = reexport || p.reexport;
            project = project || p.project;
            wildcard = wildcard || p.wildcard;
            relative = relative || p.relative;
            if (spec.empty() && !ts_node_is_null(p.source)) {
                spec = import_spec(p.prefix, p.source);
                angled = std::string_view(ts_node_type(p.source)) == "system_lib_string";
                called = loads(p.source);
            }
            if (!ts_node_is_null(p.name) && seen.insert(span_key(p.name)).second) {
                beside = beside || ts_node_start_byte(p.name) < ts_node_start_byte(p.part);
                const auto bound = parse::node_text(p.name, source_, p.name_cut);
                f.imports.bound_names.push_back(
                    f.language == "python" ? intern(without_blanks(bound)) : intern(bound));
                f.imports.exported_names.push_back(
                    intern(p.exported.empty() ? exported_name(p.name, source_) : p.exported));
            }
        }
        const auto statement = imports_[i - 1].statement;
        if (f.language == "python") {
            spec = without_blanks(spec);
        }
        if (f.language == "scala") {
            const auto visible = visible_span(statement, f.language, python, {});
            for (const auto& each : scala.of(statement)) {
                add_scala_import(f.imports, intern, each, statement, visible);
            }
            continue;
        }
        if (reexport && spec.empty() && exports_own(statement)) {
            exported_aliases(f, statement, first);
            continue;
        }
        if (std::string_view(ts_node_type(statement)) == "import_declaration") {
            for (const TSNode token : parse::children(statement)) {
                if (std::string_view(ts_node_type(token)) == "static") {
                    spec.insert(0, "static ");
                    break;
                }
            }
        }
        if (std::string_view(ts_node_type(statement)) == "namespace_use_clause") {
            spec.insert(0, php_use_kind(statement));
        }
        if (std::string_view(ts_node_type(statement)) == "import_alias") {
            spec.insert(0, "namespace ");
        }
        const bool rust = f.language == "rust";
        const bool lua = f.language == "lua" || f.language == "luau";
        // `pub(super) use`, `pub(in a) use`: shown in one module alone, no re-export;
        // `pub(self) use` is a private one.
        const auto restriction = rust ? rust_restriction(statement, source_) : std::string{};
        reexport = reexport && restriction.empty() &&
                   (!lua || returns_one(parse::parent_of(statement), source_));
        if (angled) {
            f.cpp.edit().angled.push_back(static_cast<std::uint32_t>(f.imports.spec.size()));
        }
        f.imports.spec.push_back(intern(wildcard ? spec + ".*" : spec));
        f.imports.reexport.push_back(reexport ? 1 : 0);
        f.imports.project_wide.push_back(project ? 1 : 0);
        // Lua's `if x then require "more" end`, `x and require "more"`.
        const bool in_block = lua && f.imports.bound_names.size() == first &&
                              parse::type_of(parse::parent_of(statement)) != "chunk";
        f.imports.conditional.push_back(rust && rust_conditional(statement, source_)
                                            ? Imports::kConditional
                                        : called                   ? Imports::kCalled
                                        : relative                 ? Imports::kRelative
                                        : in_block                 ? Imports::kInBlock
                                        : takes_default(statement) ? Imports::kDefault
                                                                   : 0);
        f.imports.restriction.push_back(restriction == "self" ? StrRef{} : intern(restriction));
        // `require "strict"` binds nothing: what it runs, it runs for everyone. A Rust
        // glob and an Elixir directive hold where they stand.
        const bool binds =
            f.imports.bound_names.size() != first || f.language == "rust" || f.language == "elixir";
        const auto visible = binds ? visible_span(statement, f.language, python, {}) : Span{};
        f.imports.visible.push_back(visible);
        // A Python name declared `global` or `nonlocal` leaves the statement's
        // scope; `import pkg.sub` binds `pkg`.
        for (auto k = first; k < f.imports.bound_names.size(); ++k) {
            const auto name = f.str(f.imports.bound_names[k]);
            f.imports.bound_visible.push_back(
                f.language == "python"
                    ? visible_span(statement, f.language, python, name.substr(0, name.find('.')))
                    : visible);
        }
        f.imports.range.push_back(range_of(beside ? statement : imports_[i - 1].part));
        f.imports.first_bound.push_back(first);
        f.imports.bound_count.push_back(static_cast<std::uint32_t>(f.imports.bound_names.size()) -
                                        first);
    }
}

} // namespace ulsp::analysis::extract::detail
