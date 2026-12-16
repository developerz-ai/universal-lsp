// L3 navigation: definition, declaration, typeDefinition (best effort),
// implementation, references, documentHighlight.
#include "engine/index/reference_sites.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"
#include "lsp/type_imports.hpp"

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
    if (const auto local =
            python_local_definition(*view, view->facts(context.stop()), *cursor, context.stop())) {
        rpc::MutDoc& out = context.out();
        auto result = out.array();
        out.push(result, location_json(out, view->uri(), view->locator(), local->begin, local->end,
                                       service.encoding()));
        return result;
    }
    Places places(service);
    auto symbols = resolve(service, view, *cursor, context.stop());
    for (std::size_t i = 0, found = symbols.size(); i < found; ++i) {
        for (Symbol& twin : twins(service, symbols[i], context.stop())) {
            symbols.push_back(std::move(twin));
        }
    }
    return locations(context.out(), places, symbols, service.encoding(), context.stop());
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

rpc::MutVal type_definition(Service& service, rpc::RequestContext& context, const ViewPtr& view) {
    const auto cursor = request_cursor(context, view, service.encoding());
    if (!cursor) {
        return context.out().null();
    }
    const FileFacts& facts = view->facts(context.stop());
    std::vector<std::uint32_t> rows;
    for (std::uint32_t b = 0; b < facts.bindings.size(); ++b) {
        if (facts.str(facts.bindings.name[b]) == cursor->name) {
            rows.push_back(b);
        }
    }
    std::string_view path;
    if (const auto seen = facts.binding_at(rows, cursor->enclosing, cursor->begin); seen.row) {
        path = type_path(facts.str(facts.bindings.type[*seen.row]));
    }
    const Context ctx = context_of(service, *view, context.stop());
    auto import_result = type_import(service, facts, *view, path, ctx, *cursor, context.stop());
    auto* imported = import_result ? &*import_result : nullptr;
    const bool local_alias = imported && !imported->local_alias.empty();
    if (local_alias) {
        path = imported->local_alias;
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
        if (imported && !jvm_short_type && !local_alias) {
            break;
        }
        const DefKind kind = facts.defs.kind[d];
        if (facts.str(facts.defs.name[d]) != type ||
            ((type != path || local_alias) && facts.str(facts.defs.qualified_name[d]) != path) ||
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
        const auto add = [&](Symbol symbol) {
            const auto at = place(places, symbol, context.stop());
            if (at && kept.emplace(at->text.uri, at->name.begin).second) {
                symbols.push_back(std::move(symbol));
            }
            return symbols.size() < kMaxGuesses;
        };
        const auto keep = [&](Row row) {
            const auto& table = ctx.snap->symbols();
            if (!type_kind(table.kind[row]) ||
                (type != path && table.qualified_name(row) != path)) {
                return true;
            }
            return add(symbol_for_row(service, ctx.folder, ctx.snap, row, true, context.stop()));
        };
        if (imported && !local_alias) {
            for (auto& symbol : imported->targets) {
                if (!add(std::move(symbol))) {
                    break;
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
