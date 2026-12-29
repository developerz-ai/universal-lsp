#include "lsp/imported_python.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/resolve/python_bound.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::graph::EdgeKind;
using analysis::parse::type_of;
using analysis::resolve::PythonBound;

std::string_view text_of(const DocView& view, TSNode node) {
    return analysis::parse::node_text(node, view.text());
}

bool is_field(TSNode parent, std::string_view name, TSNode node) {
    return ts_node_eq(node, analysis::parse::field(parent, name));
}

std::string_view directory(std::string_view path) {
    const auto cut = path.rfind('/');
    return cut == std::string_view::npos ? std::string_view{} : path.substr(0, cut);
}

/// `store/tills` of `store/tills.py`, `store` of `store/__init__.py`.
std::string_view module_path(std::string_view path) {
    for (const std::string_view end : {".py", ".pyi", ".pyw"}) {
        if (path.ends_with(end)) {
            path.remove_suffix(end.size());
            break;
        }
    }
    constexpr std::string_view package = "/__init__";
    return path.ends_with(package) ? path.substr(0, path.size() - package.size()) : path;
}

/// `store/tills` of `store.tills`.
std::string slashed(std::string_view dotted) {
    std::string out(dotted);
    std::ranges::replace(out, '.', '/');
    return out;
}

bool ends_in(std::string_view path, std::string_view tail) {
    return path == tail || (path.ends_with(tail) && path[path.size() - tail.size() - 1] == '/');
}

/// The modules that the files of a snapshot import, by the words of the statement. `facts`: those
/// of the document that asks, as its text is now.
class Modules final : public analysis::resolve::PythonModules {
public:
    Modules(const Context& ctx, const FileFacts& facts)
        : snap_(*ctx.snap), own_(*ctx.file), facts_(facts) {}

    const FileFacts* facts(std::uint32_t file) override {
        const auto& record = snap_.files()[file];
        return file == own_          ? &facts_
               : record->is_config() ? nullptr
                                     : &record->extracted->surface();
    }

    Named named(std::uint32_t file, std::uint32_t row, std::string_view item) override {
        const FileFacts& its = *facts(file);
        const std::string spec(its.str(its.imports.spec[row]));
        Named out;
        if (const auto module = called(file, spec)) {
            out.module.push_back(*module);
        }
        if (const auto dot = spec.ends_with('.') ? "" : "."; !item.empty()) {
            if (const auto beside = called(file, spec + dot + std::string(item))) {
                out.beside.push_back(*beside);
            }
        }
        return out;
    }

    /// The file of the module at `path`, `store/tills`: a file or a package.
    std::optional<std::uint32_t> at(const std::string& path) const {
        for (const std::string_view end : {"/__init__.py", ".py", "/__init__.pyi", ".pyi"}) {
            if (const auto file = snap_.file_index(path + std::string(end))) {
                return file;
            }
        }
        return std::nullopt;
    }

    /// The file that `from`, a file, means by module `spec`: `store.tills`, `..parts`.
    std::optional<std::uint32_t> called(std::uint32_t from, std::string_view spec) {
        if (spec.starts_with('.')) {
            const auto there = from_here(from, spec);
            return there ? at(*there) : std::nullopt;
        }
        const auto want = slashed(spec);
        std::optional<std::uint32_t> found;
        for (const auto& edge : snap_.graph().out(snap_.file_node(from))) {
            const auto& to = snap_.graph().ref(edge.node);
            if (edge.kind != EdgeKind::imports || to.row != indexer::kNoIndex || to.file == found) {
                continue;
            }
            const auto path = module_path(snap_.files()[to.file]->path);
            // `import store`, a library, beside `from app import store`: the longer one has it.
            if (!ends_in(path, want) || spelled(from, path) > want.size()) {
                continue;
            }
            if (found) {
                return std::nullopt; // two roots have one
            }
            found = to.file;
        }
        return found;
    }

    std::string_view path(std::uint32_t file) const {
        return module_path(snap_.files()[file]->path);
    }

private:
    /// Where `..parts` leads from `file`; nullopt above the workspace, as the index has it.
    std::optional<std::string> from_here(std::uint32_t file, std::string_view spec) const {
        const auto rest = std::min(spec.find_first_not_of('.'), spec.size());
        auto dir = directory(snap_.files()[file]->path);
        for (std::size_t up = 1; up < rest; ++up) {
            if (dir.empty()) {
                return std::nullopt;
            }
            dir = directory(dir);
        }
        auto out = std::string(dir);
        if (rest < spec.size()) {
            out += (out.empty() ? "" : "/") + slashed(spec.substr(rest));
        }
        return out;
    }

    /// The length of the longest path that an import of `from` spells the module at `path` by.
    std::size_t spelled(std::uint32_t from, std::string_view path) {
        const FileFacts& facts = *this->facts(from);
        const auto& imports = facts.imports;
        std::size_t longest = 0;
        const auto weigh = [&](const std::string& way) {
            longest = ends_in(path, way) ? std::max(longest, way.size()) : longest;
        };
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            const auto spec = facts.str(imports.spec[i]);
            const auto leads =
                spec.starts_with('.') ? from_here(from, spec) : std::optional(slashed(spec));
            if (!leads) {
                continue;
            }
            const std::string& module = *leads;
            weigh(module);
            for (auto k = imports.first_bound[i];
                 k < imports.first_bound[i] + imports.bound_count[i]; ++k) {
                const auto there = facts.str(imports.exported_names[k]);
                weigh(module + "/" +
                      std::string(there.empty() ? facts.str(imports.bound_names[k]) : there));
            }
        }
        return longest;
    }

    const indexer::IndexSnapshot& snap_;
    std::uint32_t own_;
    const FileFacts& facts_;
};

Symbol whole(const Context& ctx, std::uint32_t file) {
    return {.folder = ctx.folder, .snap = ctx.snap, .view = {}, .name = {}, .module = file};
}

/// The import statement around `path`, the `store.tills` or the `Till` in it, or a null node; a
/// name with an `as` has a node of its own between them.
TSNode statement_of(TSNode path) {
    auto up = ts_node_parent(path);
    if (type_of(up) == "aliased_import" || type_of(up) == "relative_import") {
        up = ts_node_parent(up);
    }
    const auto type = type_of(up);
    return type == "import_statement" || type == "import_from_statement" ? up : TSNode{};
}

/// `..parts` of `from ..parts import coins`.
std::string module_of(const DocView& view, TSNode statement) {
    constexpr std::string_view name = "module_name";
    const auto node = analysis::parse::field(statement, name);
    std::string out(ts_node_is_null(node) ? std::string_view{} : text_of(view, node));
    std::erase_if(out, [](char c) { return c == ' ' || c == '\t'; });
    return out;
}

TSNode name_at(const analysis::parse::TreeHandle& tree, std::uint32_t begin, std::uint32_t end) {
    const auto node =
        ts_node_named_descendant_for_byte_range(ts_tree_root_node(tree.get()), begin, end);
    return type_of(node) == "identifier" ? node : TSNode{};
}

/// The words by which the import statement around `name` takes it from a module: `Till` of `store`,
/// by either name of `import Till as Base`; "" for the module itself. nullopt outside of one.
std::optional<std::string_view> listed(const DocView& view, TSNode name) {
    auto path = ts_node_parent(name);
    if (type_of(path) == "aliased_import") { // `Base`: what stands before it
        constexpr std::string_view field = "name";
        path = analysis::parse::field(path, field);
    }
    const auto statement = type_of(path) == "dotted_name" ? statement_of(path) : TSNode{};
    if (ts_node_is_null(statement)) {
        return std::nullopt;
    }
    return type_of(statement) == "import_statement" ? std::string_view{} : text_of(view, path);
}

/// What the statement around `at` takes by `item`.
PythonBound taken_at(Modules& modules, const FileFacts& facts, std::uint32_t file, std::uint32_t at,
                     std::string_view item) {
    const auto& range = facts.imports.range;
    const auto row = std::ranges::find_if(range, [at](const analysis::extract::Range& r) {
        return r.bytes.begin <= at && at < r.bytes.end;
    });
    return row == range.end()
               ? PythonBound{}
               : python_taken(modules, file, static_cast<std::uint32_t>(row - range.begin()), item);
}

/// What `name` is where it is used, as far as an import binds it.
PythonBound bound(Modules& modules, const FileFacts& facts, std::uint32_t file, const DocView& view,
                  TSNode name) {
    const auto parent = ts_node_parent(name);
    if ((type_of(parent) == "attribute" && is_field(parent, "attribute", name)) ||
        (type_of(parent) == "keyword_argument" && is_field(parent, "name", name))) {
        return {}; // a member of something, a parameter
    }
    const auto text = text_of(view, name);
    const auto at = ts_node_start_byte(name);
    const auto& imports = facts.imports;
    std::optional<PythonBound> own; // of an import in the function around it
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        for (auto k = imports.first_bound[i]; k < imports.first_bound[i] + imports.bound_count[i];
             ++k) {
            const auto seen = imports.bound_visible[k];
            if (facts.str(imports.bound_names[k]) == text && at >= seen.begin && at < seen.end) {
                if (own) {
                    return {}; // which of them runs is not told
                }
                own = python_taken(modules, file, i, facts.str(imports.exported_names[k]));
            }
        }
    }
    if (own) {
        return *std::move(own);
    }
    const bool imported =
        std::ranges::any_of(analysis::extract::top_bindings(facts, text), [](const auto& by) {
            return by.by != analysis::extract::TopBinding::By::definition;
        });
    return imported ? python_bound(modules, std::span(&file, 1), text,
                                   runs_at(facts, at, definition_at(facts, at)))
                    : PythonBound{};
}

} // namespace

std::optional<std::vector<Symbol>> python_module(Service& service, const DocView& view,
                                                 std::uint32_t offset,
                                                 const std::stop_token& stop) {
    const auto tree = view.tree();
    const auto name = tree ? name_at(tree, offset, offset) : TSNode{};
    const auto path = ts_node_is_null(name) ? TSNode{} : ts_node_parent(name);
    const auto statement = type_of(path) == "dotted_name" ? statement_of(path) : TSNode{};
    if (ts_node_is_null(statement)) {
        return std::nullopt;
    }
    const bool relative = type_of(ts_node_parent(path)) == "relative_import";
    const bool from = type_of(statement) == "import_from_statement";
    if (from && !relative && !is_field(statement, "module_name", path)) {
        return std::nullopt; // a name it takes
    }
    const Context ctx = context_of(service, view, stop);
    std::vector<Symbol> out;
    if (!ctx.snap || !ctx.folder || !ctx.file) {
        return out;
    }
    Modules modules(ctx, view.facts(stop));
    const auto spec = from ? module_of(view, statement) : std::string(text_of(view, path));
    const auto file = modules.called(*ctx.file, spec);
    if (!file) {
        return out;
    }
    // At `store` of `store.tills` the package, where that has a file.
    auto here = modules.path(*file);
    bool behind = false;
    for (const TSNode each : analysis::parse::named_children(path)) {
        here = behind ? directory(here) : here;
        behind = behind || ts_node_eq(each, name);
    }
    out.push_back(whole(ctx, modules.at(std::string(here)).value_or(*file)));
    return out;
}

std::optional<std::vector<Symbol>> python_imported(Service& service, const DocView& view,
                                                   const Cursor& cursor,
                                                   const std::stop_token& stop) {
    const auto tree = view.tree();
    const auto name = tree ? name_at(tree, cursor.begin, cursor.end) : TSNode{};
    const Context ctx = context_of(service, view, stop);
    if (ts_node_is_null(name) || !ctx.snap || !ctx.folder || !ctx.file) {
        return std::nullopt;
    }
    const FileFacts& facts = view.facts(stop);
    Modules modules(ctx, facts);
    const auto in_statement = listed(view, name);
    const auto has =
        in_statement ? taken_at(modules, facts, *ctx.file, ts_node_start_byte(name), *in_statement)
                     : bound(modules, facts, *ctx.file, view, name);
    std::vector<Symbol> found;
    for (const auto [file, def] : has.defs) {
        if (const auto row = indexed_row(*ctx.snap, file, *modules.facts(file), def);
            row != kNoRow) {
            found.push_back(symbol_for_row(service, ctx.folder, ctx.snap, row, has.one(), stop));
        }
    }
    for (const auto file : has.modules) {
        found.push_back(whole(ctx, file));
        found.back().certain = has.one();
    }
    // `Till` of `from lib import Till as Theirs` is the library's, whatever is called so here.
    const bool renamed = in_statement && type_of(ts_node_parent(name)) != "dotted_name";
    const bool aliased =
        in_statement && type_of(ts_node_parent(ts_node_parent(name))) == "aliased_import";
    return found.empty() && !renamed && !aliased ? std::nullopt : std::optional(std::move(found));
}

} // namespace ulsp::lsp::detail
