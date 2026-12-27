#include "lsp/imported.hpp"

#include "lsp/module_exports.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace ulsp::lsp::detail {
namespace {

std::string_view type_of(TSNode node) {
    return ts_node_is_null(node) ? std::string_view{} : std::string_view(ts_node_type(node));
}

std::string_view text_of(const DocView& view, TSNode node) {
    const auto begin = ts_node_start_byte(node);
    return std::string_view(view.text()).substr(begin, ts_node_end_byte(node) - begin);
}

TSNode field(TSNode node, std::string_view name) {
    return ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size()));
}

TSNode around(TSNode root, std::uint32_t begin, std::uint32_t end) {
    return ts_node_named_descendant_for_byte_range(root, begin, end);
}

/// Whether the string `literal` stands where a module is named.
bool names_a_module(const DocView& view, TSNode literal) {
    const auto parent = ts_node_parent(literal);
    if (type_of(parent) == "arguments") {
        const auto callee = field(ts_node_parent(parent), "function");
        return !ts_node_is_null(callee) && ts_node_eq(ts_node_named_child(parent, 0), literal) &&
               (type_of(callee) == "import" || text_of(view, callee) == "require");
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

} // namespace

bool script(std::string_view language) {
    return language == "typescript" || language == "tsx" || language == "javascript";
}

std::optional<std::vector<Symbol>> module_named(Service& service, const DocView& view,
                                                std::uint32_t offset, const std::stop_token& stop) {
    const auto tree =
        script(view.facts(stop).language) ? view.tree() : analysis::parse::TreeHandle{};
    if (!tree) {
        return std::nullopt;
    }
    auto literal = around(ts_tree_root_node(tree.get()), offset, offset);
    if (type_of(literal) == "string_fragment") {
        literal = ts_node_parent(literal);
    }
    if (type_of(literal) != "string" || !names_a_module(view, literal)) {
        return std::nullopt;
    }
    std::vector<Symbol> out;
    const Context ctx = context_of(service, view, stop);
    if (!ctx.snap || !ctx.folder) {
        return out;
    }
    if (const auto file = module_file(service, ctx, unquoted(text_of(view, literal)), stop)) {
        out.push_back(
            {.folder = ctx.folder, .snap = ctx.snap, .view = {}, .name = {}, .module = *file});
    }
    return out;
}

std::vector<Symbol> imported(Service& service, const DocView& view, const Cursor& cursor,
                             const std::stop_token& stop) {
    const FileFacts& facts = view.facts(stop);
    const auto tree = script(facts.language) ? view.tree() : analysis::parse::TreeHandle{};
    if (!tree) {
        return {};
    }
    const auto name = around(ts_tree_root_node(tree.get()), cursor.begin, cursor.end);
    const auto type = type_of(name);
    if (type != "identifier" && type != "type_identifier" &&
        type != "shorthand_property_identifier") {
        return {}; // a member's name, a key: no import binds those
    }
    const Context ctx = context_of(service, view, stop);
    if (!ctx.snap || !ctx.folder) {
        return {};
    }
    if (const auto statement = statement_of(name); !ts_node_is_null(statement)) {
        const auto item = ts_node_parent(name);
        const auto as = type_of(item);
        auto taken = exported_path(view, statement, cursor.name, {});
        if (as == "import_specifier" || as == "export_specifier") {
            taken = text_of(view, field(item, "name"));
        } else if (as == "namespace_export") { // `export * as tills from`: the module
            taken.emplace();
        }
        return taken
                   ? exported_by(service, ctx, unquoted(text_of(view, field(statement, "source"))),
                                 *taken, stop)
                   : std::vector<Symbol>{};
    }
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            const auto seen = im.bound_visible[k];
            if (im.reexport[i] != 0 || facts.str(im.bound_names[k]) != cursor.name ||
                (!seen.empty() && (cursor.begin < seen.begin || cursor.begin >= seen.end))) {
                continue;
            }
            const auto statement = around(ts_tree_root_node(tree.get()), im.range[i].bytes.begin,
                                          im.range[i].bytes.end);
            if (type_of(statement) != "import_statement") {
                continue; // `const till = require("./till")`: a value
            }
            const auto taken = exported_path(view, statement, cursor.name, {});
            return taken ? exported_by(service, ctx, facts.str(im.spec[i]), *taken, stop)
                         : std::vector<Symbol>{};
        }
    }
    return {};
}

} // namespace ulsp::lsp::detail
