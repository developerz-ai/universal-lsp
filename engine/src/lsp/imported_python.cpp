#include "lsp/imported_python.hpp"

#include "analysis/parse/children.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::graph::EdgeKind;

std::string_view type_of(TSNode node) {
    return ts_node_is_null(node) ? std::string_view{} : std::string_view(ts_node_type(node));
}

std::string_view text_of(const DocView& view, TSNode node) {
    const auto begin = ts_node_start_byte(node);
    return std::string_view(view.text()).substr(begin, ts_node_end_byte(node) - begin);
}

bool is_field(TSNode parent, std::string_view name, TSNode node) {
    return ts_node_eq(node, ts_node_child_by_field_name(parent, name.data(),
                                                        static_cast<std::uint32_t>(name.size())));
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

/// What an import takes: `item` of module `spec`.
struct Taken {
    std::string spec;
    std::string item; // empty: the module

    friend bool operator==(const Taken&, const Taken&) = default;
};

/// What the imports of a file bind `name` to, of those whose names `sees` says are seen. More than
/// one after `try` and `except ImportError`: which of them runs is not told.
template <typename Sees>
std::vector<Taken> brought(const FileFacts& facts, std::string_view name, const Sees& sees) {
    const auto& imports = facts.imports;
    std::vector<Taken> out;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        for (auto k = imports.first_bound[i]; k < imports.first_bound[i] + imports.bound_count[i];
             ++k) {
            if (facts.str(imports.bound_names[k]) != name || !sees(imports.bound_visible[k])) {
                continue;
            }
            // `import store.tills as tills` says no item: the module.
            Taken one{std::string(facts.str(imports.spec[i])),
                      std::string(facts.str(imports.exported_names[k]))};
            if (std::ranges::find(out, one) == out.end()) {
                out.push_back(std::move(one));
            }
        }
    }
    return out;
}

/// The modules that a file hands on whole: `.tills` of `from .tills import *`.
std::vector<std::string_view> starred(const FileFacts& facts) {
    const auto& imports = facts.imports;
    std::vector<std::string_view> out;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        if (imports.bound_count[i] == 1 &&
            facts.str(imports.bound_names[imports.first_bound[i]]) == "*") {
            out.push_back(facts.str(imports.spec[i]));
        }
    }
    return out;
}

/// The modules that the files of a snapshot import, by the words of the statement.
class Modules {
public:
    Modules(const Context& ctx, const std::stop_token& stop) : snap_(*ctx.snap), stop_(stop) {}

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
    std::optional<std::uint32_t> named(std::uint32_t from, std::string_view spec) const {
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

    /// What `from` gets by `what`, as Python looks: what the module has of the name, and then the
    /// file beside it that is called so.
    std::vector<Symbol> taken(Service& service, const Context& ctx, std::uint32_t from,
                              const Taken& what) const {
        Asked asked;
        return taken(service, ctx, from, what, asked, 0);
    }

    Symbol whole(const Context& ctx, std::uint32_t file) const {
        return {.folder = ctx.folder, .snap = ctx.snap, .view = {}, .name = {}, .module = file};
    }

    std::string_view path(std::uint32_t file) const {
        return module_path(snap_.files()[file]->path);
    }

private:
    /// The names that modules were asked for: two packages may hand on each other.
    using Asked = std::set<std::pair<std::uint32_t, std::string>>;

    static constexpr int most = 8; // packages that hand it on

    std::vector<Symbol> taken(Service& service, const Context& ctx, std::uint32_t from,
                              const Taken& what, Asked& asked, int depth) const {
        const auto module = named(from, what.spec);
        if (what.item.empty()) {
            return module ? std::vector{whole(ctx, *module)} : std::vector<Symbol>{};
        }
        if (module) {
            if (auto has = held(service, ctx, *module, what.item, asked, depth)) {
                return std::move(*has);
            }
        }
        const auto beside =
            named(from, what.spec + (what.spec.ends_with('.') ? "" : ".") + what.item);
        return beside ? std::vector{whole(ctx, *beside)} : std::vector<Symbol>{};
    }

    /// What `module` calls `item`: what it defines, what it imports by the name, and then what it
    /// takes whole from others. nullopt: nothing that it says.
    std::optional<std::vector<Symbol>> held(Service& service, const Context& ctx,
                                            std::uint32_t module, const std::string& item,
                                            Asked& asked, int depth) const {
        if (snap_.files()[module]->is_config() || depth == most ||
            !asked.emplace(module, item).second) {
            return std::nullopt;
        }
        const FileFacts& facts = snap_.files()[module]->extracted->surface();
        std::vector<Symbol> out;
        for (const Row row : snap_.rows_of_file(module)) {
            const auto def = snap_.row_def(row);
            if (facts.defs.parent[def] == kNone && facts.str(facts.defs.name[def]) == item) {
                out.push_back(symbol_for_row(service, ctx.folder, ctx.snap, row, true, stop_));
            }
        }
        if (!out.empty()) {
            return out;
        }
        // What a function or a class of it imports is no name of the module.
        const auto handed =
            brought(facts, item, [](analysis::extract::Span seen) { return seen.empty(); });
        // `from . import coins`, of the package that `coins` is in: the file.
        const bool itself = handed.size() == 1 && handed.front().item == item &&
                            named(module, handed.front().spec) == module;
        if (!handed.empty() && !itself) {
            return handed.size() == 1
                       ? taken(service, ctx, module, handed.front(), asked, depth + 1)
                       : std::vector<Symbol>{};
        }
        if (item.starts_with('_')) {
            return std::nullopt; // `*` has it only where an `__all__` says so
        }
        std::size_t told = 0;
        for (const auto spec : starred(facts)) {
            const auto there = named(module, spec);
            if (auto some =
                    there ? held(service, ctx, *there, item, asked, depth + 1) : std::nullopt) {
                std::ranges::move(*some, std::back_inserter(out));
                ++told;
            }
        }
        if (told > 1) { // the statement that runs last has it: `try` and `except` do not tell
            std::ranges::for_each(out, [](Symbol& each) { each.certain = false; });
        }
        return told == 0 ? std::nullopt : std::optional(std::move(out));
    }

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
    std::size_t spelled(std::uint32_t from, std::string_view path) const {
        const FileFacts& facts = snap_.files()[from]->extracted->surface();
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
    std::stop_token stop_;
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
    const auto node = ts_node_child_by_field_name(statement, name.data(),
                                                  static_cast<std::uint32_t>(name.size()));
    std::string out(ts_node_is_null(node) ? std::string_view{} : text_of(view, node));
    std::erase_if(out, [](char c) { return c == ' ' || c == '\t'; });
    return out;
}

TSNode name_at(const analysis::parse::TreeHandle& tree, std::uint32_t begin, std::uint32_t end) {
    const auto node =
        ts_node_named_descendant_for_byte_range(ts_tree_root_node(tree.get()), begin, end);
    return type_of(node) == "identifier" ? node : TSNode{};
}

/// What the import statement around `name` takes by it: `Till` of `store`, by either name of
/// `import Till as Base`. nullopt outside of one.
std::optional<Taken> listed(const DocView& view, TSNode name) {
    auto path = ts_node_parent(name);
    if (type_of(path) == "aliased_import") { // `Base`: what stands before it
        constexpr std::string_view field = "name";
        path = ts_node_child_by_field_name(path, field.data(),
                                           static_cast<std::uint32_t>(field.size()));
    }
    const auto statement = type_of(path) == "dotted_name" ? statement_of(path) : TSNode{};
    if (ts_node_is_null(statement)) {
        return std::nullopt;
    }
    std::string words(text_of(view, path));
    return type_of(statement) == "import_statement"
               ? Taken{std::move(words), {}}
               : Taken{module_of(view, statement), std::move(words)};
}

/// The same of the import that binds `name` where it is used.
std::optional<Taken> bound(const DocView& view, TSNode name, const std::stop_token& stop) {
    const auto parent = ts_node_parent(name);
    if ((type_of(parent) == "attribute" && is_field(parent, "attribute", name)) ||
        (type_of(parent) == "keyword_argument" && is_field(parent, "name", name))) {
        return std::nullopt; // a member of something, a parameter
    }
    const auto at = ts_node_start_byte(name);
    auto out = brought(view.facts(stop), text_of(view, name), [at](analysis::extract::Span seen) {
        return seen.empty() || (at >= seen.begin && at < seen.end);
    });
    return out.size() == 1 ? std::optional(std::move(out.front())) : std::nullopt;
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
    const Modules modules(ctx, stop);
    const auto spec = from ? module_of(view, statement) : std::string(text_of(view, path));
    const auto file = modules.named(*ctx.file, spec);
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
    out.push_back(modules.whole(ctx, modules.at(std::string(here)).value_or(*file)));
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
    const auto in_statement = listed(view, name);
    const auto taken = in_statement ? in_statement : bound(view, name, stop);
    if (!taken) {
        return std::nullopt;
    }
    auto found = Modules(ctx, stop).taken(service, ctx, *ctx.file, *taken);
    // `Till` of `from lib import Till as Theirs` is the library's, whatever is called so here.
    const bool renamed = in_statement && type_of(ts_node_parent(name)) != "dotted_name";
    const bool aliased =
        in_statement && type_of(ts_node_parent(ts_node_parent(name))) == "aliased_import";
    return found.empty() && !renamed && !aliased ? std::nullopt : std::optional(std::move(found));
}

} // namespace ulsp::lsp::detail
