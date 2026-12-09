// L3 navigation: definition, declaration, typeDefinition (best effort),
// implementation, references, documentHighlight.
#include "analysis/resolve/js_modules.hpp"
#include "engine/index/reference_sites.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"

#include <algorithm>
#include <filesystem>
#include <set>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;

std::optional<Cursor> request_cursor(const rpc::RequestContext& context, const ViewPtr& view,
                                     text::PositionEncoding encoding) {
    const std::uint32_t offset = request_offset(context, *view, encoding);
    return cursor_at(*view, view->facts(context.stop()), offset);
}

rpc::MutVal locations(rpc::MutDoc& out, Places& places, const std::vector<Symbol>& symbols,
                      text::PositionEncoding encoding, const std::stop_token& stop) {
    rpc::MutVal list = out.array();
    std::set<std::pair<std::string, std::uint32_t>> seen;
    for (const Symbol& symbol : symbols) {
        if (const auto at = place(places, symbol, stop);
            at && seen.emplace(at->text.uri, at->name.begin).second) {
            out.push(list, location_of(out, *at, encoding));
        }
    }
    return list;
}

rpc::MutVal definition(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const auto cursor = request_cursor(context, view, service.encoding());
    if (!cursor) {
        return context.out().null();
    }
    Places places(service);
    return locations(context.out(), places, resolve(service, view, *cursor, context.stop()),
                     service.encoding(), context.stop());
}

/// `*pkg.Foo<T>`, `&mut pkg.Foo`, `pkg.Foo[]` -> `pkg.Foo`.
std::string_view type_path(std::string_view type) {
    while (!type.empty() && (type.front() == '*' || type.front() == '&' || type.front() == ' ')) {
        type.remove_prefix(1);
    }
    if (type.starts_with("mut ")) {
        type.remove_prefix(4);
    }
    return type.substr(0, type.find_first_of("<[( "));
}

bool type_kind(NodeKind kind) noexcept {
    return kind == NodeKind::class_ || kind == NodeKind::struct_ || kind == NodeKind::interface ||
           kind == NodeKind::trait || kind == NodeKind::enum_ || kind == NodeKind::type_alias ||
           kind == NodeKind::type;
}

bool jvm(std::string_view language) {
    return language == "java" || language == "kotlin";
}

struct TypeImport {
    std::string path;
    std::vector<std::uint32_t> files;
    bool local_alias = false;
    bool exact_path = false;
};

bool names_binding(const FileFacts& facts, std::size_t i, std::string_view name) {
    const auto& im = facts.imports;
    for (std::size_t k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
        if (facts.str(im.bound_names[k]) == name) {
            return true;
        }
    }
    return false;
}

std::string_view node_text(const DocView& view, TSNode node) {
    const auto start = ts_node_start_byte(node);
    return std::string_view(view.text()).substr(start, ts_node_end_byte(node) - start);
}

/// Namespace imports consume the binding. Named imports keep their exported
/// name and replace only the local alias (e.g. Renamed.Widget -> Outer.Widget).
std::optional<std::string> exported_type_path(const DocView& view, TSNode statement,
                                              std::string_view bound, std::string_view tail) {
    const auto clause = ts_node_named_child(statement, 0);
    for (std::uint32_t i = 0; i < ts_node_named_child_count(clause); ++i) {
        const auto child = ts_node_named_child(clause, i);
        const std::string_view kind = ts_node_type(child);
        if (kind == "namespace_import" && node_text(view, ts_node_named_child(child, 0)) == bound) {
            return std::string(tail);
        }
        if (kind != "named_imports") {
            continue;
        }
        for (std::uint32_t j = 0; j < ts_node_named_child_count(child); ++j) {
            const auto specifier = ts_node_named_child(child, j);
            const auto original = ts_node_child_by_field_name(specifier, "name", 4);
            const auto alias = ts_node_child_by_field_name(specifier, "alias", 5);
            if (!ts_node_is_null(original) &&
                node_text(view, ts_node_is_null(alias) ? original : alias) == bound) {
                return std::string(node_text(view, original)) + "." + std::string(tail);
            }
        }
    }
    return std::nullopt;
}

/// Walk the exact modules exported under the requested path. Direct
/// declarations shadow re-exports and unrelated imports are never traversed.
void exported_type_files(const indexer::IndexSnapshot& snap, std::uint32_t file,
                         std::string_view path, std::set<std::uint32_t>& visited,
                         std::vector<std::uint32_t>& out, unsigned depth = 0) {
    constexpr unsigned max_depth = 8;
    if (depth > max_depth || !visited.insert(file).second) {
        return;
    }
    const auto& rec = *snap.files()[file];
    if (!rec.extracted) {
        return;
    }
    const auto& table = snap.symbols();
    for (const auto row : snap.rows_of_file(file)) {
        if (type_kind(table.kind[row]) && table.qualified_name(row) == path) {
            out.push_back(file);
            return;
        }
    }
    const auto& facts = rec.extracted->facts();
    const auto& im = facts.imports;
    const auto head = path.substr(0, path.find('.'));
    for (std::size_t i = 0; i < im.size(); ++i) {
        if (im.reexport[i] == 0 || (im.bound_count[i] != 0 && !names_binding(facts, i, head))) {
            continue;
        }
        const auto target = analysis::resolve::js_relative_module(
            rec.path, facts.str(im.spec[i]),
            [&](std::string_view p) { return snap.file_index(p); });
        if (target) {
            exported_type_files(snap, *target, path, visited, out, depth + 1);
        }
    }
}

std::optional<TypeImport> ts_type_import(const FileFacts& facts, const DocView& view,
                                         const Context& ctx, const Cursor& cursor,
                                         std::string_view spelled, std::size_t dot) {
    const auto syntax = view.tree();
    if (!syntax) {
        return std::nullopt;
    }
    const auto root = ts_tree_root_node(syntax.get());
    const auto& im = facts.imports;
    const auto bound = spelled.substr(0, dot);
    const auto tail = spelled.substr(dot + 1);
    std::optional<TypeImport> result;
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
        const auto spec = facts.str(im.spec[i]);
        const std::string_view kind = ts_node_type(stmt);
        if (kind == "import_alias" && spec.starts_with("namespace ")) {
            result = TypeImport{.path = std::string(spec.substr(10)) + "." + std::string(tail),
                                .files = {},
                                .local_alias = true,
                                .exact_path = true};
            nearest = width;
        } else if (kind == "import_statement") {
            auto path = exported_type_path(view, stmt, bound, tail);
            result = TypeImport{
                .path = path.value_or(std::string(tail)), .files = {}, .exact_path = true};
            nearest = width;
            if (path && ctx.snap) {
                const auto file = analysis::resolve::js_relative_module(
                    ctx.relative, spec,
                    [&](std::string_view p) { return ctx.snap->file_index(p); });
                if (file) {
                    std::set<std::uint32_t> visited;
                    exported_type_files(*ctx.snap, *file, result->path, visited, result->files);
                }
            }
        }
    }
    return result;
}

std::optional<TypeImport> type_import(const FileFacts& facts, const DocView& view,
                                      std::string_view spelled, const Context& ctx,
                                      const Cursor& cursor) {
    const auto dot = spelled.find('.');
    if ((facts.language == "typescript" || facts.language == "tsx") &&
        dot != std::string_view::npos) {
        return ts_type_import(facts, view, ctx, cursor, spelled, dot);
    }
    if (!jvm(facts.language) || dot != std::string_view::npos) {
        return std::nullopt;
    }
    const auto& im = facts.imports;
    for (std::size_t i = 0; i < im.size(); ++i) {
        if (!names_binding(facts, i, spelled)) {
            continue;
        }
        TypeImport found{.path = std::string(spelled), .files = {}};
        if (ctx.snap && ctx.file) {
            std::string module(facts.str(im.spec[i]));
            std::ranges::replace(module, '.', '/');
            const auto& snap = *ctx.snap;
            for (const auto& edge : snap.graph().out(snap.file_node(*ctx.file))) {
                if (edge.kind != EdgeKind::imports) {
                    continue;
                }
                const auto& target = snap.graph().ref(edge.node);
                const std::string_view file = snap.files()[target.file]->path;
                const auto stem = file.substr(0, file.rfind('.'));
                if (target.row == kNoRow &&
                    (stem == module || (stem.size() > module.size() && stem.ends_with(module) &&
                                        stem[stem.size() - module.size() - 1] == '/'))) {
                    found.files.push_back(target.file);
                }
            }
        }
        return found;
    }
    return std::nullopt;
}

rpc::MutVal type_definition(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const auto cursor = request_cursor(context, view, service.encoding());
    if (!cursor) {
        return context.out().null();
    }
    const FileFacts& facts = view->facts(context.stop());
    std::string_view path;
    for (std::size_t b = 0; b < facts.bindings.size(); ++b) {
        if (facts.str(facts.bindings.name[b]) != cursor->name) {
            continue;
        }
        const std::uint32_t scope = facts.bindings.scope[b];
        for (std::uint32_t e = cursor->enclosing;; e = facts.defs.parent[e]) {
            if (e == scope) {
                path = type_path(facts.str(facts.bindings.type[b]));
                break;
            }
            if (e == kNone) {
                break;
            }
        }
    }
    const Context ctx = context_of(service, *view);
    const auto import_result = type_import(facts, *view, path, ctx, *cursor);
    const auto* imported = import_result ? &*import_result : nullptr;
    const bool local_alias = imported && imported->local_alias;
    if (local_alias) {
        path = imported->path;
    }
    const auto separator = path.find_last_of(".:");
    const auto type = separator == std::string_view::npos ? path : path.substr(separator + 1);
    if (type.empty()) {
        return context.out().null(); // the type is not known: unknown, never a guess
    }
    std::vector<Symbol> symbols;
    const bool jvm_short_type = jvm(facts.language) && type == path;
    std::uint32_t nearest_scope = kNone;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (imported && imported->exact_path && !local_alias) {
            break;
        }
        const DefKind kind = facts.defs.kind[d];
        if (facts.str(facts.defs.name[d]) != type ||
            (type != path && facts.str(facts.defs.qualified_name[d]) != path) ||
            (kind != DefKind::class_ && kind != DefKind::interface && kind != DefKind::type)) {
            continue;
        }
        if (jvm_short_type) {
            // A member type in an enclosing scope can shadow an import. A
            // member of an unrelated class in the same file cannot.
            const auto scope = facts.defs.parent[d];
            auto enclosing = cursor->enclosing;
            std::uint32_t distance = 0;
            while (enclosing != scope && enclosing != kNone) {
                enclosing = facts.defs.parent[enclosing];
                ++distance;
            }
            if (enclosing != scope || (imported && scope == kNone) || distance > nearest_scope) {
                continue;
            }
            if (distance < nearest_scope) {
                nearest_scope = distance;
                symbols.clear();
            }
        }
        symbols.push_back({nullptr, nullptr, kNoRow, view, d, true, std::string(type)});
    }
    Places places(service);
    if (symbols.empty() && ctx.snap) {
        // Filter, resolve and deduplicate first, then cap: the cap counts
        // locations the answer will hold, never non-types, rows whose
        // definition is gone from an unsaved buffer, or repeats.
        std::set<std::pair<std::string, std::uint32_t>> kept;
        const auto keep = [&](Row row) {
            const auto& table = ctx.snap->symbols();
            const auto expected = imported ? std::string_view(imported->path) : path;
            if (!type_kind(table.kind[row]) || table.name(row) != type ||
                ((type != expected || (imported && imported->exact_path)) &&
                 table.qualified_name(row) != expected)) {
                return true;
            }
            Symbol symbol =
                symbol_for_row(service, ctx.folder, ctx.snap, row, true, context.stop());
            const auto at = place(places, symbol, context.stop());
            if (at && kept.emplace(at->text.uri, at->name.begin).second) {
                symbols.push_back(std::move(symbol));
            }
            return symbols.size() < kMaxGuesses;
        };
        if (imported && !local_alias) {
            for (const auto file : imported->files) {
                for (const Row row : ctx.snap->rows_of_file(file)) {
                    if (!keep(row)) {
                        return locations(context.out(), places, symbols, service.encoding(),
                                         context.stop());
                    }
                }
            }
        } else {
            for_same_name_rows(*ctx.snap, type, facts.language, keep);
            if (symbols.size() < kMaxGuesses && jvm(facts.language)) {
                for_same_name_rows(*ctx.snap, type, facts.language == "java" ? "kotlin" : "java",
                                   keep);
            }
        }
    }
    return locations(context.out(), places, symbols, service.encoding(), context.stop());
}

rpc::MutVal implementation(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const auto cursor = request_cursor(context, view, service.encoding());
    if (!cursor) {
        return context.out().null();
    }
    std::vector<Symbol> found;
    for (const Symbol& symbol : resolve(service, view, *cursor, context.stop())) {
        if (!symbol.snap || symbol.row == kNoRow) {
            continue;
        }
        const indexer::IndexSnapshot& snap = *symbol.snap;
        for (const indexer::QueryEdge& e : snap.graph().in(snap.row_node(symbol.row))) {
            const indexer::NodeRef& source = snap.graph().ref(e.node);
            const bool implements = e.kind == EdgeKind::implements || e.kind == EdgeKind::extends ||
                                    e.kind == EdgeKind::extends_candidate ||
                                    e.kind == EdgeKind::overrides;
            if (implements && source.row != indexer::kNoIndex) {
                found.push_back(symbol_for_row(service, symbol.folder, symbol.snap, source.row,
                                               !analysis::graph::is_candidate(e.kind),
                                               context.stop()));
            }
        }
    }
    Places places(service);
    return locations(context.out(), places, found, service.encoding(), context.stop());
}

rpc::MutVal find_references(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const auto cursor = request_cursor(context, view, service.encoding());
    if (!cursor) {
        return context.out().null();
    }
    const rpc::JsonValue ctx = context.params().field("context");
    const bool declaration = ctx.present() && ctx.field("includeDeclaration").present() &&
                             ctx.require("includeDeclaration").as_bool();
    Places places(service);
    rpc::MutDoc& out = context.out();
    rpc::MutVal list = out.array();
    for (const Symbol& symbol : resolve(service, view, *cursor, context.stop())) {
        context.throw_if_cancelled();
        for (const Site& site : references(service, places, symbol, declaration, context.stop())) {
            out.push(list, location_json(out, site.text.uri, *site.text.locator, site.span.begin,
                                         site.span.end, service.encoding()));
        }
        if (symbol.certain) {
            break; // a proven target answers alone; guesses answer together
        }
    }
    return list;
}

rpc::MutVal highlight(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const auto cursor = request_cursor(context, view, service.encoding());
    if (!cursor) {
        return context.out().null();
    }
    // Same-name occurrences in this document: definitions and writes are
    // Write (3), every other use Read (2).
    const FileFacts& facts = view->facts(context.stop());
    rpc::MutDoc& out = context.out();
    rpc::MutVal list = out.array();
    const auto add = [&](analysis::extract::Span span, std::int64_t kind) {
        rpc::MutVal item = out.object();
        out.set(item, "range",
                range_json(out, view->locator(), span.begin, span.end, service.encoding()));
        out.set(item, "kind", out.integer(kind));
        out.push(list, item);
    };
    std::set<std::uint32_t> seen;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.str(facts.defs.name[d]) == cursor->name &&
            seen.insert(facts.defs.name_range[d].bytes.begin).second) {
            add(facts.defs.name_range[d].bytes, 3);
        }
    }
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.str(facts.refs.name[r]) != cursor->name) {
            continue;
        }
        const auto span = identifier_in(view->text(), facts.refs.range[r].bytes, cursor->name);
        if (seen.insert(span.begin).second) {
            add(span, facts.refs.context[r] == analysis::extract::RefContext::write ? 3 : 2);
        }
    }
    if (seen.empty()) {
        add({cursor->begin, cursor->end}, 1); // a bare word: at least itself
    }
    return list;
}

} // namespace

void advertise_navigation(rpc::MutDoc& out, rpc::MutVal capabilities) {
    for (const char* provider :
         {"definitionProvider", "declarationProvider", "typeDefinitionProvider",
          "implementationProvider", "referencesProvider", "documentHighlightProvider"}) {
        out.set(capabilities, provider, out.boolean(true));
    }
}

void register_navigation(Service& service, rpc::Dispatcher& dispatcher) {
    const auto bind = [&service](auto fn) {
        return
            [&service, fn](rpc::RequestContext& c, const ViewPtr& v) { return fn(service, c, v); };
    };
    service.add_document_request(dispatcher, "textDocument/definition", Tier::structure,
                                 bind(definition));
    // No language here separates declarations from definitions yet: the
    // definition is the declaration (C/C++ headers will refine this).
    service.add_document_request(dispatcher, "textDocument/declaration", Tier::structure,
                                 bind(definition));
    service.add_document_request(dispatcher, "textDocument/typeDefinition", Tier::structure,
                                 bind(type_definition));
    service.add_document_request(dispatcher, "textDocument/implementation", Tier::structure,
                                 bind(implementation));
    service.add_document_request(dispatcher, "textDocument/references", Tier::structure,
                                 bind(find_references));
    service.add_document_request(dispatcher, "textDocument/documentHighlight", Tier::structure,
                                 bind(highlight));
}

} // namespace ulsp::lsp::detail
