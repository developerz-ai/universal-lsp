#include "lsp/module_exports.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/resolve/js_modules.hpp"
#include "analysis/resolve/project_config.hpp"
#include "lsp/files_now.hpp"
#include "lsp/type_imports.hpp"

#include <set>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::resolve::FileId;
using analysis::resolve::ProjectConfig;

using analysis::parse::field;

TSNode named_child(TSNode node, std::string_view kind) {
    for (const TSNode child : analysis::parse::named_children(node)) {
        if (ts_node_type(child) == kind) {
            return child;
        }
    }
    return {};
}

std::string_view node_text(const DocView& view, TSNode node) {
    if (ts_node_is_null(node)) {
        return {};
    }
    const auto start = ts_node_start_byte(node);
    return std::string_view(view.text()).substr(start, ts_node_end_byte(node) - start);
}

std::string_view module_spec(const DocView& view, TSNode statement) {
    const auto source = node_text(view, field(statement, "source"));
    return source.size() >= 2 ? source.substr(1, source.size() - 2) : std::string_view{};
}

TSNode renamed(TSNode specifier) {
    const auto alias = field(specifier, "alias");
    return ts_node_is_null(alias) ? field(specifier, "name") : alias;
}

bool has_token(TSNode node, std::string_view token) {
    for (const TSNode child : analysis::parse::children(node)) {
        if (ts_node_type(child) == token) {
            return true;
        }
    }
    return false;
}

bool exported_inside_namespace(const analysis::extract::Defs& defs, std::uint32_t def) {
    for (; defs.parent[def] != kNone; def = defs.parent[def]) {
        if ((defs.modifiers[def] & analysis::extract::modifier::exported) == 0) {
            return false;
        }
    }
    return true;
}

/// The name that `statement` gives as the default export: empty for none.
std::string_view default_in(const DocView& view, TSNode statement) {
    if (std::string_view(ts_node_type(statement)) != "export_statement" ||
        !module_spec(view, statement).empty()) {
        return {};
    }
    if (has_token(statement, "default")) {
        const auto declaration = field(statement, "declaration");
        const auto value = field(statement, "value");
        return !ts_node_is_null(declaration) ? node_text(view, field(declaration, "name"))
               : !ts_node_is_null(value) && std::string_view(ts_node_type(value)) == "identifier"
                   ? node_text(view, value)
                   : std::string_view{};
    }
    if (has_token(statement, "=")) {
        return node_text(view, named_child(statement, "identifier"));
    }
    const auto clause = named_child(statement, "export_clause");
    if (!ts_node_is_null(clause)) {
        for (const TSNode item : analysis::parse::named_children(clause)) {
            if (node_text(view, renamed(item)) == "default") {
                return node_text(view, field(item, "name"));
            }
        }
    }
    return {};
}

} // namespace

std::optional<std::string> exported_path(const DocView& view, TSNode statement,
                                         std::string_view bound, std::string_view tail) {
    const auto clause = named_child(statement, "import_clause");
    for (const TSNode child : analysis::parse::named_children(clause)) {
        const std::string_view kind = ts_node_type(child);
        if (kind == "namespace_import" &&
            node_text(view, named_child(child, "identifier")) == bound) {
            return std::string(tail);
        }
        if (kind == "identifier" && node_text(view, child) == bound) {
            return tail.empty() ? std::string("default") : "default." + std::string(tail);
        }
        if (kind == "named_imports") {
            for (const TSNode specifier : analysis::parse::named_children(child)) {
                if (node_text(view, renamed(specifier)) == bound) {
                    std::string path(node_text(view, field(specifier, "name")));
                    if (!tail.empty()) {
                        path += '.';
                        path += tail;
                    }
                    return path;
                }
            }
        }
    }
    return std::nullopt;
}

namespace {

using ExportStep = std::pair<FileId, std::string>;

/// The exports of modules: of the types alone, or with `any` of whatever they are.
class Exports {
public:
    Exports(Service& service, const Context& ctx, const std::stop_token& stop, bool any = false)
        : service_(service), ctx_(ctx), stop_(stop), any_(any), files_(service, ctx, stop) {}

    std::vector<Symbol> find(std::string_view spec, std::string path) {
        std::vector<Symbol> targets;
        follow(ctx_.relative, spec, std::move(path));
        std::set<ExportStep> visited;
        while (!pending_.empty() && !stop_.stop_requested()) {
            auto step = std::move(pending_.back());
            pending_.pop_back();
            if (visited.insert(step).second) {
                visit(step.first, step.second, targets);
            }
        }
        return targets;
    }

    /// Where what was asked for is from, when that is no module of the workspace.
    const std::optional<Exported::Outside>& outside() const { return outside_; }

    std::optional<FileId> resolve(std::string_view importer, std::string_view spec) {
        return module(importer, spec).file;
    }

    /// The path of what resolve() gave, and whether that is a file of the snapshot.
    std::string_view path(FileId file) { return files_.path(file); }

    bool indexed(FileId file) const { return files_.indexed(file); }

private:
    analysis::resolve::JsModule module(std::string_view importer, std::string_view spec) {
        if (!spec.starts_with('.') && !config_) {
            config_.emplace(ctx_.folder->root.string());
            for (const auto& record : ctx_.snap->files()) {
                if (stop_.stop_requested()) {
                    return {};
                }
                if (record->is_config()) {
                    (void)config_->set(record->path, record->config);
                }
            }
        }
        return analysis::resolve::js_module(
            importer, spec, [&](std::string_view path) { return files_.at(path); },
            config_ ? &*config_ : nullptr);
    }

    /// `path` is exported from module `spec`: goes on there.
    void follow(std::string_view importer, std::string_view spec, std::string path) {
        const auto next = module(importer, spec);
        if (next.file) {
            pending_.emplace_back(*next.file, std::move(path));
        } else if (next.external) {
            outside_ = {.spec = std::string(spec), .name = std::move(path)};
        }
    }

    void local(FileId file, const ViewPtr& view, std::string_view path,
               std::vector<Symbol>& targets) const {
        const auto& facts = view->facts(stop_);
        const auto& defs = facts.defs;
        for (std::uint32_t def = 0; def < defs.size(); ++def) {
            if (facts.str(defs.qualified_name[def]) != path) {
                continue;
            }
            if (!any_ && !analysis::extract::names_type(defs.kind[def])) {
                continue;
            }
            if (!exported_inside_namespace(defs, def)) {
                continue;
            }
            const auto row =
                indexed(file) ? indexed_row(*ctx_.snap, file, *view, def, stop_) : kNoRow;
            targets.push_back({ctx_.folder, ctx_.snap, row, view, def, true,
                               std::string(facts.str(defs.name[def]))});
        }
    }

    static void anonymous_class(const ViewPtr& view, TSNode node, std::vector<Symbol>& targets) {
        const std::string_view kind = ts_node_type(node);
        if ((kind != "class" && kind != "class_declaration") ||
            !ts_node_is_null(field(node, "name")) || ts_node_has_error(node)) {
            return;
        }
        for (const TSNode token : analysis::parse::children(node)) {
            if (!ts_node_is_named(token) && std::string_view(ts_node_type(token)) == "class") {
                const analysis::extract::Span span{ts_node_start_byte(token),
                                                   ts_node_end_byte(token)};
                targets.push_back({.folder = {},
                                   .snap = {},
                                   .view = view,
                                   .name = "default",
                                   .syntax_span = span});
                return;
            }
        }
    }

    /// The names `declaration` declares: of `const a = 1, b = 2` both.
    static std::vector<TSNode> declared(TSNode declaration) {
        const auto name = field(declaration, "name");
        if (!ts_node_is_null(name)) {
            return {name};
        }
        std::vector<TSNode> out;
        for (const TSNode child : analysis::parse::named_children(declaration)) {
            if (std::string_view(ts_node_type(child)) == "variable_declarator") {
                out.push_back(field(child, "name"));
            }
        }
        return out;
    }

    void visit(FileId file, std::string_view path, std::vector<Symbol>& targets) {
        if (path.empty()) {              // `import * as till`: the module
            if (any_ && indexed(file)) { // no answer names a module that only an editor has
                targets.push_back({.folder = ctx_.folder,
                                   .snap = ctx_.snap,
                                   .view = {},
                                   .name = {},
                                   .module = file});
            }
            return;
        }
        const auto importer = files_.path(file);
        const auto view = indexed(file) ? source_view(service_, ctx_, importer) : files_.view(file);
        if (!view) {
            return;
        }
        const auto syntax = view->tree();
        if (!syntax) {
            return;
        }
        const auto root = ts_tree_root_node(syntax.get());
        const auto dot = path.find('.');
        const auto head = path.substr(0, dot);
        const auto tail = dot == std::string_view::npos ? std::string_view{} : path.substr(dot);
        bool explicit_export = false;
        std::vector<std::string_view> stars;

        for (const TSNode statement : analysis::parse::named_children(root)) {
            if (stop_.stop_requested()) {
                break;
            }
            if (std::string_view(ts_node_type(statement)) != "export_statement") {
                continue;
            }
            const auto spec = module_spec(*view, statement);
            const auto declaration = field(statement, "declaration");
            if (!ts_node_is_null(declaration)) {
                const bool by_default = has_token(statement, "default");
                const auto names = declared(declaration);
                for (const TSNode each : names) {
                    const auto name = node_text(*view, each);
                    if ((by_default ? "default" : name) == head) {
                        explicit_export = true;
                        local(file, view, std::string(name) + std::string(tail), targets);
                    }
                }
                if (names.empty() && by_default && head == "default") {
                    explicit_export = true;
                    if (tail.empty()) {
                        anonymous_class(view, declaration, targets);
                    }
                }
                continue;
            }

            const auto value = field(statement, "value");
            if (head == "default" && !ts_node_is_null(value) && has_token(statement, "default")) {
                explicit_export = true;
                if (std::string_view(ts_node_type(value)) == "identifier") {
                    local_export(file, view, root, importer, node_text(*view, value), tail,
                                 targets);
                } else if (tail.empty()) {
                    anonymous_class(view, value, targets);
                }
                continue;
            }

            const auto clause = named_child(statement, "export_clause");
            const auto space = named_child(statement, "namespace_export");
            if (!ts_node_is_null(clause)) {
                for (const TSNode item : analysis::parse::named_children(clause)) {
                    if (node_text(*view, renamed(item)) != head) {
                        continue;
                    }
                    explicit_export = true;
                    const auto actual = node_text(*view, field(item, "name"));
                    if (spec.empty()) {
                        local_export(file, view, root, importer, actual, tail, targets);
                    } else {
                        follow(importer, spec, std::string(actual) + std::string(tail));
                    }
                }
            } else if (!ts_node_is_null(space)) {
                if (node_text(*view, named_child(space, "identifier")) == head ||
                    node_text(*view, named_child(space, "string")) == head) {
                    explicit_export = true;
                    follow(importer, spec, std::string(tail.substr(tail.empty() ? 0 : 1)));
                }
            } else if (!spec.empty() && head != "default") {
                stars.push_back(spec);
            }
        }
        if (!explicit_export) {
            for (const auto spec : stars) {
                if (const auto next = resolve(importer, spec)) {
                    pending_.emplace_back(*next, path);
                }
            }
        }
    }

    void local_export(FileId file, const ViewPtr& view, TSNode root, std::string_view importer,
                      std::string_view name, std::string_view tail, std::vector<Symbol>& targets) {
        const auto count = targets.size();
        local(file, view, std::string(name) + std::string(tail), targets);
        if (targets.size() == count) {
            follow_import(*view, root, importer, name, tail);
        }
    }

    void follow_import(const DocView& view, TSNode root, std::string_view importer,
                       std::string_view name, std::string_view tail) {
        if (!tail.empty()) {
            tail.remove_prefix(1);
        }
        for (const TSNode statement : analysis::parse::named_children(root)) {
            if (stop_.stop_requested()) {
                break;
            }
            if (std::string_view(ts_node_type(statement)) != "import_statement") {
                continue;
            }
            const auto spec = module_spec(view, statement);
            if (spec.empty()) {
                continue;
            }
            if (auto path = exported_path(view, statement, name, tail)) {
                follow(importer, spec, std::move(*path));
            }
        }
    }

    Service& service_;
    const Context& ctx_;
    const std::stop_token& stop_;
    bool any_;
    FilesNow files_; // a module may be in a document alone
    std::optional<Exported::Outside> outside_;
    std::optional<ProjectConfig> config_;
    std::vector<ExportStep> pending_;
};

} // namespace

std::optional<std::uint32_t> module_file(Service& service, const Context& ctx,
                                         std::string_view spec, const std::stop_token& stop) {
    Exports exports(service, ctx, stop);
    const auto file = exports.resolve(ctx.relative, spec);
    return file && exports.indexed(*file) ? file : std::nullopt;
}

std::vector<std::string> module_files(Service& service, const Context& ctx,
                                      std::span<const std::string_view> specs,
                                      const std::stop_token& stop) {
    Exports exports(service, ctx, stop); // which reads the configuration of the paths once
    std::vector<std::string> out;
    for (const auto spec : specs) {
        const auto file = exports.resolve(ctx.relative, spec);
        out.emplace_back(file ? exports.path(*file) : std::string_view{});
    }
    return out;
}

std::vector<Symbol> exported_types(Service& service, const Context& ctx, std::string_view spec,
                                   std::string path, const std::stop_token& stop) {
    return Exports(service, ctx, stop).find(spec, std::move(path));
}

Exported exported_by(Service& service, const Context& ctx, std::string_view spec,
                     std::string_view name, const std::stop_token& stop) {
    Exports exports(service, ctx, stop, true);
    auto targets = exports.find(spec, std::string(name));
    return {.targets = std::move(targets), .outside = exports.outside()};
}

std::optional<std::string> ambient_default(Service& service, const Context& ctx,
                                           std::string_view spec, std::string_view language,
                                           const std::stop_token& stop) {
    std::optional<std::string> out;
    for_same_name_rows(*ctx.snap, spec, language, [&](Row row) {
        const auto& record = *ctx.snap->files()[ctx.snap->row_file(row)];
        const auto def = ctx.snap->row_def(row);
        const auto& defs = record.extracted->surface().defs;
        if (defs.kind[def] != analysis::extract::DefKind::module || defs.parent[def] != kNone) {
            return true;
        }
        const auto view = source_view(service, ctx, record.path);
        const auto tree = view ? view->tree() : analysis::parse::TreeHandle{};
        if (!tree) {
            return true;
        }
        for (const TSNode statement :
             analysis::parse::named_children(ts_tree_root_node(tree.get()))) {
            const auto module = named_child(statement, "module"); // of `declare`
            const auto name = ts_node_is_null(module) ? std::string_view{}
                                                      : node_text(*view, field(module, "name"));
            if (name.size() < 2 || name.substr(1, name.size() - 2) != spec) {
                continue;
            }
            for (const TSNode each : analysis::parse::named_children(field(module, "body"))) {
                if (const auto found = default_in(*view, each); !out && !found.empty()) {
                    out = found;
                }
            }
        }
        return !out && !stop.stop_requested();
    });
    return out;
}

} // namespace ulsp::lsp::detail
