#include "lsp/type_imports.hpp"

#include "analysis/resolve/js_modules.hpp"
#include "analysis/resolve/project_config.hpp"

#include <algorithm>
#include <set>

namespace ulsp::lsp::detail {

using analysis::graph::NodeKind;

bool type_kind(NodeKind kind) noexcept {
    return kind == NodeKind::class_ || kind == NodeKind::struct_ || kind == NodeKind::interface ||
           kind == NodeKind::trait || kind == NodeKind::enum_ || kind == NodeKind::type_alias ||
           kind == NodeKind::type;
}

bool jvm(std::string_view language) {
    return language == "java" || language == "kotlin";
}

namespace {

using analysis::extract::DefKind;
using analysis::resolve::FileId;
using analysis::resolve::ProjectConfig;

bool names_binding(const FileFacts& facts, std::size_t i, std::string_view name) {
    const auto& im = facts.imports;
    for (std::size_t k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
        if (facts.str(im.bound_names[k]) == name) {
            return true;
        }
    }
    return false;
}

TSNode field(TSNode node, std::string_view name) {
    return ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size()));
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

ViewPtr source_view(Service& service, const Context& ctx, std::string_view path) {
    try {
        return service.documents().view(service.uri_for(*ctx.folder, path));
    } catch (const core::ProtocolError&) {
        return {}; // indexed source removed before this request opened it
    }
}

TSNode renamed(TSNode specifier) {
    const auto alias = field(specifier, "alias");
    return ts_node_is_null(alias) ? field(specifier, "name") : alias;
}

bool has_token(TSNode node, std::string_view token) {
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
        if (ts_node_type(ts_node_child(node, i)) == token) {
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

/// A namespace import consumes its binding. A named import substitutes the
/// module's exported name for the local alias.
std::optional<std::string> exported_type_path(const DocView& view, TSNode statement,
                                              std::string_view bound, std::string_view tail) {
    const auto clause = ts_node_named_child(statement, 0);
    for (std::uint32_t i = 0; i < ts_node_named_child_count(clause); ++i) {
        const auto child = ts_node_named_child(clause, i);
        const std::string_view kind = ts_node_type(child);
        if (kind == "namespace_import" && node_text(view, ts_node_named_child(child, 0)) == bound) {
            return tail.empty() ? std::nullopt : std::optional(std::string(tail));
        }
        if (kind == "identifier" && node_text(view, child) == bound) {
            return tail.empty() ? std::string("default") : "default." + std::string(tail);
        }
        if (kind == "named_imports") {
            for (std::uint32_t j = 0; j < ts_node_named_child_count(child); ++j) {
                const auto specifier = ts_node_named_child(child, j);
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

using ExportStep = std::pair<FileId, std::string>;

class ModuleTypes {
public:
    ModuleTypes(Service& service, const Context& ctx, const std::stop_token& stop)
        : service_(service), ctx_(ctx), stop_(stop) {}

    std::vector<Symbol> find(std::string_view spec, std::string path) {
        std::vector<Symbol> targets;
        if (const auto first = resolve(ctx_.relative, spec)) {
            pending_.emplace_back(*first, std::move(path));
        }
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

private:
    std::optional<FileId> resolve(std::string_view importer, std::string_view spec) {
        if (!spec.starts_with('.') && !config_) {
            config_.emplace(ctx_.folder->root.string());
            for (const auto& record : ctx_.snap->files()) {
                if (stop_.stop_requested()) {
                    return std::nullopt;
                }
                if (record->is_config()) {
                    (void)config_->set(record->path, record->config);
                }
            }
        }
        return analysis::resolve::js_module(
                   importer, spec,
                   [&](std::string_view path) { return ctx_.snap->file_index(path); },
                   config_ ? &*config_ : nullptr)
            .file;
    }

    void local(FileId file, const ViewPtr& view, std::string_view path,
               std::vector<Symbol>& targets) const {
        const auto& facts = view->facts(stop_);
        const auto& defs = facts.defs;
        for (std::uint32_t def = 0; def < defs.size(); ++def) {
            if (facts.str(defs.qualified_name[def]) != path) {
                continue;
            }
            const auto kind = defs.kind[def];
            if (kind != DefKind::class_ && kind != DefKind::interface && kind != DefKind::type) {
                continue;
            }
            if (!exported_inside_namespace(defs, def)) {
                continue;
            }
            const auto row = indexed_row(*ctx_.snap, file, facts, def);
            targets.push_back({ctx_.folder, ctx_.snap, row, view, def, true,
                               std::string(facts.str(defs.name[def]))});
        }
    }

    void visit(FileId file, std::string_view path, std::vector<Symbol>& targets) {
        const auto& importer = ctx_.snap->files()[file]->path;
        const auto view = source_view(service_, ctx_, importer);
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

        for (std::uint32_t i = 0; i < ts_node_named_child_count(root) && !stop_.stop_requested();
             ++i) {
            const auto statement = ts_node_named_child(root, i);
            if (std::string_view(ts_node_type(statement)) != "export_statement") {
                continue;
            }
            const auto spec = module_spec(*view, statement);
            const auto declaration = field(statement, "declaration");
            if (!ts_node_is_null(declaration)) {
                const auto name = node_text(*view, field(declaration, "name"));
                const auto exported = has_token(statement, "default") ? "default" : name;
                if (!name.empty() && exported == head) {
                    explicit_export = true;
                    local(file, view, std::string(name) + std::string(tail), targets);
                }
                continue;
            }

            const auto payload = ts_node_named_child(statement, 0);
            if (ts_node_is_null(payload)) {
                continue;
            }
            const std::string_view kind = ts_node_type(payload);
            if (kind == "export_clause") {
                for (std::uint32_t j = 0; j < ts_node_named_child_count(payload); ++j) {
                    const auto item = ts_node_named_child(payload, j);
                    if (node_text(*view, renamed(item)) != head) {
                        continue;
                    }
                    explicit_export = true;
                    std::string actual(node_text(*view, field(item, "name")));
                    actual += tail;
                    if (spec.empty()) {
                        const auto count = targets.size();
                        local(file, view, actual, targets);
                        if (targets.size() == count) {
                            follow_import(*view, root, importer,
                                          node_text(*view, field(item, "name")), tail);
                        }
                    } else if (const auto next = resolve(importer, spec)) {
                        pending_.emplace_back(*next, std::move(actual));
                    }
                }
            } else if (kind == "namespace_export") {
                if (node_text(*view, ts_node_named_child(payload, 0)) == head) {
                    explicit_export = true;
                    if (const auto next = resolve(importer, spec); next && !tail.empty()) {
                        pending_.emplace_back(*next, tail.substr(1));
                    }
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

    void follow_import(const DocView& view, TSNode root, std::string_view importer,
                       std::string_view name, std::string_view tail) {
        if (!tail.empty()) {
            tail.remove_prefix(1);
        }
        for (std::uint32_t i = 0; i < ts_node_named_child_count(root) && !stop_.stop_requested();
             ++i) {
            const auto statement = ts_node_named_child(root, i);
            if (std::string_view(ts_node_type(statement)) != "import_statement") {
                continue;
            }
            const auto spec = module_spec(view, statement);
            if (spec.empty()) {
                continue;
            }
            if (auto path = exported_type_path(view, statement, name, tail)) {
                if (const auto next = resolve(importer, spec)) {
                    pending_.emplace_back(*next, std::move(*path));
                }
            }
        }
    }

    Service& service_;
    const Context& ctx_;
    const std::stop_token& stop_;
    std::optional<ProjectConfig> config_;
    std::vector<ExportStep> pending_;
};

std::optional<TypeImport> ts_type_import(Service& service, const FileFacts& facts,
                                         const DocView& view, const Context& ctx,
                                         const Cursor& cursor, std::string_view spelled,
                                         std::size_t dot, const std::stop_token& stop) {
    const auto syntax = view.tree();
    if (!syntax) {
        return std::nullopt;
    }
    const auto root = ts_tree_root_node(syntax.get());
    const auto& im = facts.imports;
    const auto bound = spelled.substr(0, dot);
    const auto tail = dot == std::string_view::npos ? std::string_view{} : spelled.substr(dot + 1);
    std::optional<TypeImport> result;
    std::optional<std::string> path;
    std::string_view spec;
    auto nearest = ts_node_end_byte(root);
    for (std::size_t i = 0; i < im.size(); ++i) {
        if (im.reexport[i] != 0 || !names_binding(facts, i, bound)) {
            continue;
        }
        const auto range = im.range[i].bytes;
        const auto stmt = ts_node_named_descendant_for_byte_range(root, range.begin, range.end);
        const auto scope = ts_node_parent(stmt);
        if (ts_node_is_null(scope) || cursor.begin < ts_node_start_byte(scope) ||
            cursor.begin >= ts_node_end_byte(scope)) {
            continue;
        }
        const auto width = ts_node_end_byte(scope) - ts_node_start_byte(scope);
        if (result && width >= nearest) {
            continue;
        }
        const std::string_view kind = ts_node_type(stmt);
        const auto written = facts.str(im.spec[i]);
        if (kind == "import_alias" && written.starts_with("namespace ")) {
            std::string alias(written.substr(10));
            if (!tail.empty()) {
                alias += '.';
                alias += tail;
            }
            result = TypeImport{.local_alias = std::move(alias), .targets = {}};
            path.reset();
            nearest = width;
        } else if (kind == "import_statement") {
            result = TypeImport{};
            path = exported_type_path(view, stmt, bound, tail);
            spec = written;
            nearest = width;
        }
    }
    if (result && path && ctx.snap && ctx.folder) {
        result->targets = ModuleTypes(service, ctx, stop).find(spec, std::move(*path));
    }
    return result;
}

std::string jvm_package(const DocView& view) {
    const auto syntax = view.tree();
    if (!syntax) {
        return {};
    }
    const auto root = ts_tree_root_node(syntax.get());
    for (std::uint32_t i = 0; i < ts_node_named_child_count(root); ++i) {
        const auto node = ts_node_named_child(root, i);
        const std::string_view kind = ts_node_type(node);
        if (kind != "package_declaration" && kind != "package_header") {
            continue;
        }
        for (auto j = ts_node_named_child_count(node); j > 0; --j) {
            const auto child = ts_node_named_child(node, j - 1);
            const std::string_view name_kind = ts_node_type(child);
            if (name_kind == "identifier" || name_kind == "scoped_identifier") {
                std::string name(node_text(view, child));
                std::erase_if(
                    name, [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; });
                return name;
            }
        }
    }
    return {};
}

TypeImport jvm_import(Service& service, const Context& ctx, std::string_view spec,
                      std::string_view name, const std::stop_token& stop) {
    TypeImport found;
    if (!ctx.snap) {
        return found;
    }
    const auto& snap = *ctx.snap;
    const auto keep = [&](Row row) {
        if (stop.stop_requested()) {
            return false;
        }
        const auto& table = snap.symbols();
        const auto qualified = table.qualified_name(row);
        if (!type_kind(table.kind[row]) || !spec.ends_with(qualified) ||
            spec.size() <= qualified.size() || spec[spec.size() - qualified.size() - 1] != '.') {
            return true;
        }
        const auto view = source_view(service, ctx, snap.files()[snap.row_file(row)]->path);
        if (view && jvm_package(*view) == spec.substr(0, spec.size() - qualified.size() - 1)) {
            found.targets.push_back(symbol_for_row(service, ctx.folder, ctx.snap, row, true, stop));
        }
        return true;
    };
    for_same_name_rows(snap, name, "java", keep);
    for_same_name_rows(snap, name, "kotlin", keep);
    return found;
}

} // namespace

std::optional<TypeImport> type_import(Service& service, const FileFacts& facts, const DocView& view,
                                      std::string_view spelled, const Context& ctx,
                                      const Cursor& cursor, const std::stop_token& stop) {
    const auto dot = spelled.find('.');
    if (facts.language == "typescript" || facts.language == "tsx") {
        return ts_type_import(service, facts, view, ctx, cursor, spelled, dot, stop);
    }
    if (jvm(facts.language) && dot == std::string_view::npos) {
        for (std::size_t i = 0; i < facts.imports.size(); ++i) {
            if (names_binding(facts, i, spelled)) {
                return jvm_import(service, ctx, facts.str(facts.imports.spec[i]), spelled, stop);
            }
        }
    }
    return std::nullopt;
}

} // namespace ulsp::lsp::detail
