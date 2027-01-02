#include "lsp/imported_python.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/resolve/python_bound.hpp"
#include "lsp/files_now.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::parse::type_of;
using analysis::resolve::PythonBound;
using analysis::resolve::PythonModules;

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

/// The file of the module at `path`, `store/tills`: a file or a package.
std::optional<std::uint32_t> module_at(FilesNow& files, const std::string& path) {
    for (const std::string_view end : {"/__init__.py", ".py", "/__init__.pyi", ".pyi"}) {
        if (const auto file = files.at(path + std::string(end))) {
            return file;
        }
    }
    return std::nullopt;
}

/// The modules as an editor has them: what its open documents say, those with no file too, and of
/// the rest what was indexed. No program runs a stub, and the index has no import at one; of a
/// module that has nothing else here it is where a jump leads.
class Modules final : public PythonModules {
public:
    /// For the document of `ctx`, whose text says `facts`: it may be a copy of the one that is
    /// open. All of them outlive this.
    Modules(Service& service, const Context& ctx, const FileFacts& facts,
            const std::stop_token& stop)
        : files_(service, ctx, stop), own_(files_.at(ctx.relative)), facts_(facts) {}

    /// The number of the document; nullopt: it was closed.
    std::optional<std::uint32_t> own() const { return own_; }

    const FileFacts* facts(std::uint32_t file) override {
        const auto* its = file == own_ ? &facts_ : files_.facts(file);
        return its != nullptr && its->language == "python" ? its : nullptr;
    }

    std::string_view path(std::uint32_t file) override { return files_.path(file); }

    std::optional<std::uint32_t> at(std::string_view path) override {
        if (const auto file = files_.at(path)) {
            return file;
        }
        const auto file = module_at(files_, std::string(module_path(path)));
        return file && files_.path(*file) == std::string(path) + "i" ? file : std::nullopt;
    }

    FilesNow& files() { return files_; }

private:
    FilesNow files_;
    std::optional<std::uint32_t> own_;
    const FileFacts& facts_;
};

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
PythonBound taken_at(PythonModules& modules, const FileFacts& facts, std::uint32_t file,
                     std::uint32_t at, std::string_view item) {
    const auto& range = facts.imports.range;
    const auto row = std::ranges::find_if(range, [at](const analysis::extract::Range& r) {
        return r.bytes.begin <= at && at < r.bytes.end;
    });
    return row == range.end()
               ? PythonBound{}
               : python_taken(modules, file, static_cast<std::uint32_t>(row - range.begin()), item);
}

/// `name` stands in a type: `till: Till`, `list[Till]`.
bool annotates(TSNode name) {
    for (auto up = ts_node_parent(name); !ts_node_is_null(up); up = ts_node_parent(up)) {
        const auto type = type_of(up);
        if (type == "type" || type == "block" || type == "module") {
            return type == "type";
        }
    }
    return false;
}

/// What `name` is where it is used, as far as an import binds it.
PythonBound bound(PythonModules& modules, const FileFacts& facts, std::uint32_t file,
                  const DocView& view, TSNode name) {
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
    if (analysis::extract::of_one_sort(modules.bindings(file, text))) {
        return {};
    }
    // As the resolver has it (PythonUses::bound): an annotation is read once the module is there.
    const auto last = analysis::extract::kNone;
    return python_bound(modules, std::span(&file, 1), text,
                        annotates(name) ? last : runs_at(facts, at, definition_at(facts, at)));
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
    if (!ctx.snap || !ctx.folder) {
        return out;
    }
    Modules modules(service, ctx, view.facts(stop), stop);
    const auto spec = from ? module_of(view, statement) : std::string(text_of(view, path));
    const auto importer = modules.own();
    const auto files = importer ? modules.called(*importer, spec) : std::vector<std::uint32_t>{};
    if (files.empty()) {
        return out;
    }
    const auto file = files.front();
    // At `store` of `store.tills` the package, where that has a file.
    auto here = module_path(modules.path(file));
    bool behind = false;
    for (const TSNode each : analysis::parse::named_children(path)) {
        here = behind ? directory(here) : here;
        behind = behind || ts_node_eq(each, name);
    }
    auto& shown = modules.files();
    out.push_back(shown.whole(module_at(shown, std::string(here)).value_or(file)));
    return out;
}

bool python_value(Service& service, const Context& ctx, const FileFacts& facts,
                  std::string_view name, const std::stop_token& stop) {
    if (!analysis::extract::bound_by_others_too(facts, name)) {
        return false;
    }
    const auto gives = [](const analysis::extract::TopBinding& by) {
        using By = analysis::extract::TopBinding::By;
        return (by.by == By::variable || by.by == By::value) && by.end != 0;
    };
    if (ctx.snap && ctx.folder) {
        Modules modules(service, ctx, facts, stop);
        if (const auto own = modules.own()) {
            const auto has = python_bound(modules, std::span(&*own, 1), name);
            return has.given || has.valued ||
                   std::ranges::any_of(has.defs, [&](const analysis::resolve::SymRef& def) {
                       const auto* its = modules.facts(def.file);
                       return its != nullptr &&
                              gives(analysis::extract::bound_by_definition(*its, def.def));
                   });
        }
    }
    return std::ranges::any_of(analysis::extract::TopNames(facts).of(name), gives);
}

std::vector<std::string> python_files(Service& service, const Context& ctx, const DocView& view,
                                      std::span<const std::uint32_t> rows,
                                      const std::stop_token& stop) {
    const FileFacts& facts = view.facts(stop);
    const auto& imports = facts.imports;
    std::vector<std::string> out(rows.size());
    if (!ctx.snap || !ctx.folder) {
        return out;
    }
    Modules modules(service, ctx, facts, stop);
    const auto own = modules.own();
    if (!own) {
        return out;
    }
    for (std::size_t r = 0; r < rows.size(); ++r) {
        const auto i = rows[r];
        const auto spec = facts.str(imports.spec[i]);
        const bool package = spec.find_first_not_of('.') == std::string_view::npos;
        if (package && imports.bound_count[i] == 1) {
            const auto name = facts.str(imports.exported_names[imports.first_bound[i]]);
            const auto its = python_taken(modules, *own, i, name);
            if (its.defs.empty() && its.modules.size() == 1) {
                out[r] = modules.path(its.modules.front());
                continue;
            }
        }
        if (const auto files = modules.called(*own, spec); !files.empty()) {
            out[r] = modules.path(files.front());
        }
    }
    return out;
}

std::optional<std::vector<Symbol>> python_imported(Service& service, const Context& ctx,
                                                   const DocView& view, const Cursor& cursor,
                                                   const std::stop_token& stop) {
    const auto tree = view.tree();
    const auto name = tree ? name_at(tree, cursor.begin, cursor.end) : TSNode{};
    if (ts_node_is_null(name) || !ctx.snap || !ctx.folder) {
        return std::nullopt;
    }
    const FileFacts& facts = view.facts(stop);
    Modules modules(service, ctx, facts, stop);
    const auto own = modules.own();
    if (!own) {
        return std::nullopt;
    }
    const auto in_statement = listed(view, name);
    const auto has = in_statement
                         ? taken_at(modules, facts, *own, ts_node_start_byte(name), *in_statement)
                         : bound(modules, facts, *own, view, name);
    std::vector<Symbol> found;
    for (const auto [file, def] : has.defs) {
        if (file != *own) {
            found.push_back(modules.files().symbol(file, def, has.one()));
        } else if (const auto row =
                       ctx.file ? indexed_row(*ctx.snap, file, view, def, stop) : kNoRow;
                   row != kNoRow) { // the document says itself what only it has
            found.push_back(symbol_for_row(service, ctx.folder, ctx.snap, row, has.one(), stop));
        }
    }
    for (const auto file : has.modules) {
        // What the package says it is comes before the file of the name, which nothing there runs.
        if (std::ranges::find(has.perhaps, file) == has.perhaps.end()) {
            found.push_back(modules.files().whole(file));
            found.back().certain = has.one();
        }
    }
    // `Till` of `from lib import Till as Theirs` is the library's, whatever is called so here.
    const bool renamed = in_statement && type_of(ts_node_parent(name)) != "dotted_name";
    const bool aliased =
        in_statement && type_of(ts_node_parent(ts_node_parent(name))) == "aliased_import";
    const bool elsewhere = renamed || aliased || !has.perhaps.empty();
    return found.empty() && !elsewhere ? std::nullopt : std::optional(std::move(found));
}

} // namespace ulsp::lsp::detail
