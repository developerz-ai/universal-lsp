#include "lsp/type_imports.hpp"

#include "lsp/module_exports.hpp"

namespace ulsp::lsp::detail {

bool jvm(std::string_view language) {
    return language == "java" || language == "kotlin";
}

ViewPtr source_view(Service& service, const Context& ctx, std::string_view path) {
    try {
        return service.documents().view(service.uri_for(*ctx.folder, path));
    } catch (const core::ProtocolError&) {
        return {}; // indexed source removed before this request opened it
    }
}

namespace {

bool names_binding(const FileFacts& facts, std::size_t i, std::string_view name) {
    const auto& im = facts.imports;
    for (std::size_t k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
        if (facts.str(im.bound_names[k]) == name) {
            return true;
        }
    }
    return false;
}

std::uint32_t scope_at(const FileFacts& facts, std::uint32_t scope, std::uint32_t byte) {
    for (; scope != kNone; scope = facts.defs.parent[scope]) {
        const auto range = facts.defs.range[scope].bytes;
        if (range.begin <= byte && byte < range.end) {
            break;
        }
    }
    return scope;
}

std::optional<std::string> local_type_path(const FileFacts& facts, std::string_view path,
                                           std::uint32_t scope, std::uint32_t limit,
                                           const std::stop_token& stop) {
    const auto& defs = facts.defs;
    for (; !stop.stop_requested(); scope = defs.parent[scope]) {
        auto qualified = scope == kNone ? std::string(path)
                                        : std::string(facts.str(defs.qualified_name[scope])) + "." +
                                              std::string(path);
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (analysis::extract::names_type(defs.kind[d]) &&
                facts.str(defs.qualified_name[d]) == qualified) {
                return qualified;
            }
        }
        if (scope == limit || scope == kNone) {
            break;
        }
    }
    return std::nullopt;
}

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
    auto import_scope = kNone;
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
            import_scope = scope_at(facts, cursor.enclosing, range.begin);
        } else if (kind == "import_statement") {
            result = TypeImport{};
            path = exported_path(view, stmt, bound, tail);
            spec = written;
            nearest = width;
            import_scope = scope_at(facts, cursor.enclosing, range.begin);
        }
    }
    if (result) {
        if (auto local = local_type_path(facts, spelled, cursor.enclosing, import_scope, stop)) {
            return TypeImport{.local_alias = std::move(*local), .targets = {}};
        }
        if (!result->local_alias.empty()) {
            if (auto local =
                    local_type_path(facts, result->local_alias, import_scope, kNone, stop)) {
                result->local_alias = std::move(*local);
            }
        }
    }
    if (result && path && ctx.snap && ctx.folder) {
        result->targets = exported_types(service, ctx, spec, std::move(*path), stop);
    }
    return result;
}

} // namespace

std::optional<TypeImport> type_import(Service& service, const FileFacts& facts, const DocView& view,
                                      std::string_view spelled, const Context& ctx,
                                      const Cursor& cursor, const std::stop_token& stop) {
    const auto dot = spelled.find('.');
    if (facts.language == "typescript" || facts.language == "tsx") {
        return ts_type_import(service, facts, view, ctx, cursor, spelled, dot, stop);
    }
    if (jvm(facts.language)) {
        const auto bound = spelled.substr(0, dot);
        for (std::size_t i = 0; i < facts.imports.size(); ++i) {
            if (names_binding(facts, i, bound)) {
                std::string spec(facts.str(facts.imports.spec[i]));
                if (dot != std::string_view::npos) {
                    spec += spelled.substr(dot);
                }
                return jvm_import(service, ctx, spec, facts.language, stop);
            }
        }
        if (dot != std::string_view::npos) {
            auto qualified = jvm_import(service, ctx, spelled, facts.language, stop);
            if (!qualified.targets.empty()) {
                return qualified;
            }
        }
    }
    return std::nullopt;
}

} // namespace ulsp::lsp::detail
