#include "lsp/imported.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/query_runner.hpp"
#include "lsp/asked.hpp"
#include "lsp/files_now.hpp"
#include "lsp/imported_python.hpp"
#include "lsp/module_exports.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::parse::field;
using analysis::parse::type_of;

std::string_view text_of(const DocView& view, TSNode node) {
    return analysis::parse::node_text(node, view.text());
}

TSNode around(TSNode root, std::uint32_t begin, std::uint32_t end) {
    return ts_node_named_descendant_for_byte_range(root, begin, end);
}

/// Whether a variable of the document, no import, is what the name at `offset` means.
bool is_variable(const DocView& view, std::uint32_t offset, const std::stop_token& stop) {
    const auto* names = view.names(stop);
    const auto* use = names == nullptr ? nullptr : names->at(offset);
    if (use == nullptr || use->variable == analysis::parse::LocalNames::kNoVariable) {
        return false;
    }
    const auto at = names->variables()[use->variable].position;
    return std::ranges::none_of(view.facts(stop).imports.range, [&](const auto& range) {
        return range.bytes.begin <= at && at < range.bytes.end;
    });
}

/// Whether the string `literal` stands where a module is named.
bool names_a_module(const DocView& view, TSNode literal, const std::stop_token& stop) {
    const auto parent = ts_node_parent(literal);
    if (type_of(parent) == "arguments") {
        const auto callee = field(ts_node_parent(parent), "function");
        // Behind the comments: `import(/* webpackChunkName: "a" */ "./a")`.
        TSNode first{};
        for (const TSNode child : analysis::parse::named_children(parent)) {
            if (!ts_node_is_extra(child)) {
                first = child;
                break;
            }
        }
        if (ts_node_is_null(callee) || !ts_node_eq(first, literal)) {
            return false;
        }
        return type_of(callee) == "import" ||
               (text_of(view, callee) == "require" &&
                !is_variable(view, ts_node_start_byte(callee), stop)); // `function run(require)`
    }
    static constexpr std::array<std::string_view, 4> statements{
        "import_statement", "export_statement", "import_require_clause", "module"};
    return std::ranges::find(statements, type_of(parent)) != statements.end();
}

/// The statement around `node` that takes names from a module, or a null node.
TSNode statement_of(TSNode node) {
    for (; !ts_node_is_null(node); node = ts_node_parent(node)) {
        const auto type = type_of(node);
        if (type == "import_statement" || type == "export_statement") {
            return ts_node_is_null(field(node, "source")) ? TSNode{} : node;
        }
        if (type == "statement_block") {
            break;
        }
    }
    return {};
}

std::string_view unquoted(std::string_view literal) {
    return literal.size() < 2 ? std::string_view{} : literal.substr(1, literal.size() - 2);
}

/// What a statement takes: `name` of module `spec`.
struct Taken {
    std::string_view spec;
    std::string name;
};

/// Whether an import can bind the name `node`.
bool binds(TSNode node) {
    const auto type = type_of(node);
    return type == "identifier" || type == "type_identifier" ||
           type == "shorthand_property_identifier";
}

/// `fs` of the `readFile` in `fs.readFile`, or a null node.
TSNode holder_of(TSNode name) {
    const auto parent = ts_node_parent(name);
    const auto type = type_of(parent);
    const auto of = type == "member_expression"        ? field(parent, "object")
                    : type == "nested_type_identifier" ? field(parent, "module")
                                                       : TSNode{};
    return ts_node_is_null(of) || ts_node_eq(of, name) ? TSNode{} : of;
}

/// What the statement around `name` takes by it: in `import { make as build } from "./till"` `make`
/// by either name. nullopt outside of one.
std::optional<Taken> listed(const DocView& view, TSNode name) {
    const auto statement = statement_of(name);
    if (ts_node_is_null(statement)) {
        return std::nullopt;
    }
    const auto spec = unquoted(text_of(view, field(statement, "source")));
    const auto item = ts_node_parent(name);
    const auto as = type_of(item);
    if (as == "import_specifier" || as == "export_specifier") {
        return Taken{spec, std::string(text_of(view, field(item, "name")))};
    }
    if (as == "namespace_export") { // `export * as tills from`: the module
        return Taken{spec, {}};
    }
    auto path = exported_path(view, statement, text_of(view, name), {});
    return path ? std::optional(Taken{spec, std::move(*path)}) : std::nullopt;
}

/// The `import` statement that binds what `name` means where it stands.
std::optional<TSNode> import_of(const DocView& view, TSNode root, TSNode name,
                                const std::stop_token& stop) {
    const FileFacts& facts = view.facts(stop);
    const auto& im = facts.imports;
    const auto at = ts_node_start_byte(name);
    const auto text = text_of(view, name);
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            const auto seen = im.bound_visible[k];
            if (im.reexport[i] != 0 || facts.str(im.bound_names[k]) != text ||
                (!seen.empty() && (at < seen.begin || at >= seen.end))) {
                continue;
            }
            const auto statement = around(root, im.range[i].bytes.begin, im.range[i].bytes.end);
            // Not `const till = require("./till")`, a value, nor a parameter that has the name.
            if (type_of(statement) == "import_statement" && !is_variable(view, at, stop)) {
                return statement;
            }
        }
    }
    return std::nullopt;
}

/// What a `declare module "bun" { ... }` of the workspace has under `name`, for module `spec`: as a
/// member of its `owner`, or for no owner as its own. Else what is called so deeper in it, as in
/// the type of a value; what the module itself has is never a member.
std::vector<Symbol> declared(Service& service, const Context& ctx, std::string_view spec,
                             std::string_view owner, std::string_view name,
                             std::string_view language, const std::stop_token& stop) {
    std::vector<Symbol> meant;
    std::vector<Symbol> others;
    for_same_name_rows(*ctx.snap, name, language, [&](Row row) {
        const FileFacts& facts = ctx.snap->files()[ctx.snap->row_file(row)]->extracted->surface();
        const auto def = ctx.snap->row_def(row);
        const auto module = facts.ambient_module(def);
        if (module != kNone && facts.str(facts.defs.name[module]) == spec) {
            const auto parent = facts.defs.parent[def];
            const bool top = parent == module;
            const bool own =
                owner.empty() ? top : !top && facts.str(facts.defs.name[parent]) == owner;
            if (own || owner.empty() || !top) {
                (own ? meant : others)
                    .push_back(symbol_for_row(service, ctx.folder, ctx.snap, row, false, stop));
            }
        }
        return meant.size() + others.size() < kMaxGuesses;
    });
    return meant.empty() ? others : meant;
}

} // namespace

bool script(std::string_view language) {
    return language == "typescript" || language == "tsx" || language == "javascript";
}

std::optional<std::vector<Symbol>> module_named(Service& service, const DocView& view,
                                                std::uint32_t offset, const std::stop_token& stop) {
    if (view.facts(stop).language == "python") {
        return python_module(service, view, offset, stop);
    }
    const auto tree =
        script(view.facts(stop).language) ? view.tree() : analysis::parse::TreeHandle{};
    if (!tree) {
        return std::nullopt;
    }
    auto literal = around(ts_tree_root_node(tree.get()), offset, offset);
    if (type_of(literal) == "string_fragment") {
        literal = ts_node_parent(literal);
    }
    if (type_of(literal) != "string" || !names_a_module(view, literal, stop)) {
        return std::nullopt;
    }
    std::vector<Symbol> out;
    const Context ctx = context_of(service, view, stop);
    if (!ctx.snap || !ctx.folder) {
        return out;
    }
    if (auto its = module_itself(service, ctx, unquoted(text_of(view, literal)), stop)) {
        out.push_back(std::move(*its));
    }
    return out;
}

std::optional<std::vector<std::string>> imported_files(Service& service, const Context& ctx,
                                                       const DocView& view,
                                                       std::span<const std::uint32_t> imports,
                                                       const std::stop_token& stop) {
    const FileFacts& facts = view.facts(stop);
    if (facts.language == "python") {
        return python_files(service, ctx, view, imports, stop);
    }
    if (!script(facts.language)) {
        return std::nullopt;
    }
    std::vector<std::string_view> specs;
    specs.reserve(imports.size());
    for (const auto import : imports) {
        specs.push_back(facts.str(facts.imports.spec[import]));
    }
    return module_files(service, ctx, specs, stop);
}

std::optional<std::vector<Symbol>> imported(Service& service, const Context& ctx,
                                            const DocView& view, const Cursor& cursor,
                                            const std::stop_token& stop) {
    const FileFacts& facts = view.facts(stop);
    if (facts.language == "python") {
        return python_imported(service, ctx, view, cursor, stop);
    }
    const auto tree = script(facts.language) ? view.tree() : analysis::parse::TreeHandle{};
    if (!tree) {
        return std::nullopt;
    }
    const auto root = ts_tree_root_node(tree.get());
    const auto name = around(root, cursor.begin, cursor.end);
    const auto holder = holder_of(name);
    const bool member = !ts_node_is_null(holder);
    const auto bound = member ? holder : name;
    if (!binds(bound) || !ctx.snap || !ctx.folder) {
        return std::nullopt; // the name of a member, a key: no import binds those
    }
    auto taken = member ? std::nullopt : listed(view, name);
    if (!taken) {
        const auto import = import_of(view, root, bound, stop);
        if (!import) {
            return std::nullopt;
        }
        auto path = exported_path(view, *import, text_of(view, bound), {});
        if (!path) {
            return std::nullopt;
        }
        taken = Taken{unquoted(text_of(view, field(*import, "source"))), std::move(*path)};
    }
    auto found = exported_by(service, ctx, taken->spec, taken->name, stop);
    if (found.targets.empty() && found.outside) {
        const auto& [spec, there] = *found.outside;
        // `import Host from "bun"`: what it is there, which may have another `Host`.
        const auto own = there == "default"
                             ? ambient_default(service, ctx, spec, facts.language, stop)
                             : std::optional(there);
        if (member) { // of a module that says no default, a compiler takes the whole
            return declared(service, ctx, spec, own.value_or(""), cursor.name, facts.language,
                            stop);
        }
        return own ? declared(service, ctx, spec, {}, *own, facts.language, stop)
                   : std::vector<Symbol>{};
    }
    if (member || found.targets.empty()) {
        return std::nullopt;
    }
    return std::move(found.targets);
}

bool in_import(const FileFacts& facts, const Cursor& cursor) {
    return std::ranges::any_of(facts.imports.range, [&](const analysis::extract::Range& range) {
        return range.bytes.begin <= cursor.begin && cursor.begin < range.bytes.end;
    });
}

std::vector<Symbol> resolve_imported(Asked& ask, const Cursor& cursor) {
    std::vector<Symbol> out;
    const bool importing = ask.view->declared(ask.stop).imports(cursor.begin);
    if (!importing) {
        out = resolve_past_locals(ask, cursor);
        if (std::ranges::any_of(out, &Symbol::certain)) {
            return out;
        }
    }
    if (auto taken = imported(ask.service, ask.ctx, *ask.view, cursor, ask.stop)) {
        out = std::move(*taken);
        std::erase_if(out, is_whole);
    } else if (importing) {
        out = resolve_past_locals(ask, cursor);
    }
    return out;
}

} // namespace ulsp::lsp::detail
