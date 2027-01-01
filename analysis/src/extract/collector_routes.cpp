// The definition rows of a file's routes (routes.hpp), and which function
// serves each when no reference says so.
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "constructors.hpp"
#include "def_attributes.hpp"
#include "engine/core/one_line.hpp"
#include "interner.hpp"

#include <algorithm>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

/// The source line a route starts on: `app.get("/users", show)`, whichever part
/// of it the route encloses. `starts` is where each line of `source` begins:
/// found once, not again from each of many routes on one long line; `trimmed`,
/// each line's span once its blanks are cut, for the same reason.
Span line_of(TSNode node, std::string_view source, std::span<const std::uint32_t> starts,
             std::pmr::unordered_map<std::uint32_t, Span>& trimmed) {
    const auto at = ts_node_start_byte(node);
    const auto next = std::ranges::upper_bound(starts, at);
    const auto begin = *(next - 1);
    if (const auto it = trimmed.find(begin); it != trimmed.end()) {
        return it->second.begin == it->second.end ? Span{at, at} : it->second;
    }
    const auto end = next == starts.end() ? static_cast<std::uint32_t>(source.size()) : *next - 1;
    const auto text = source.substr(begin, end - begin);
    const auto first = text.find_first_not_of(" \t");
    const auto last = text.find_last_not_of(" \t\r");
    if (first == std::string_view::npos) {
        trimmed.emplace(begin, Span{});
        return {at, at};
    }
    const Span out{static_cast<std::uint32_t>(begin + first),
                   static_cast<std::uint32_t>(begin + last + 1)};
    trimmed.emplace(begin, out);
    return out;
}

bool inside(TSNode outer, TSNode inner) {
    return !ts_node_is_null(inner) && contains(span_of(outer), inner);
}

} // namespace

void Collector::find_routes() {
    if (routes_.empty()) {
        return;
    }
    // The body of each function by its name: none when it names several.
    std::unordered_map<std::string_view, Span> bodies;
    for (const auto& d : defs_) {
        if (callable(d.kind)) {
            const auto [it, first] =
                bodies.try_emplace(parse::node_text(d.name, source_), span_of(d.node));
            if (!first && it->second != span_of(d.node)) {
                it->second = Span{};
            }
        }
    }
    served_ = std::move(routes_).compose(
        [&](std::string_view name) {
            const auto it = bodies.find(name);
            return it == bodies.end() ? Span{} : it->second;
        },
        routes_partial_);
    for (const auto& r : served_) {
        RawDef d{};
        d.kind = DefKind::route;
        d.node = r.node;
        // A name inside what the route encloses, for whoever asks where it is.
        d.name = !r.paths.empty() && inside(r.node, r.paths.front()) ? r.paths.front() : r.node;
        d.route = &r;
        defs_.push_back(d);
    }
}

void Collector::add_route(FileFacts& f, Interner& intern, Rows& rows, std::uint32_t i,
                          std::uint32_t around) const {
    const RawDef& d = *rows.kept[i];
    auto& defs = f.defs;
    const auto first = static_cast<std::uint32_t>(defs.size());
    if (rows.line_starts.empty()) {
        rows.line_starts.push_back(0);
        for (auto at = source_.find('\n'); at != std::string_view::npos;
             at = source_.find('\n', at + 1)) {
            rows.line_starts.push_back(static_cast<std::uint32_t>(at + 1));
        }
    }
    const auto signature = line_of(d.node, source_, rows.line_starts, rows.line_spans);
    for (const auto& one : d.route->served) {
        const auto name = intern(core::one_line(one.method + " " + one.path));
        defs.kind.push_back(DefKind::route);
        if (f.language == "csharp") {
            defs.csharp_identity.emplace_back();
        }
        rows.def_nodes.push_back(d.node);
        defs.name.push_back(name);
        defs.qualified_name.push_back(name);
        defs.range.push_back(rows.ranges[i]);
        defs.name_range.push_back(range_of(d.name));
        defs.signature.push_back(signature);
        defs.doc.emplace_back();
        defs.visibility.push_back(Visibility::unspecified);
        defs.modifiers.push_back(0);
        defs.parent.push_back(around);
        defs.ordinal.push_back(rows.ordinals[definition_key(name, DefKind::route)]++);
        defs.type.emplace_back();
        defs.receiver.emplace_back();
        defs.parameters.emplace_back();
        defs.block.emplace_back(); // what sees a route is no question asked
        if (!one.controller.empty()) {
            f.routes.edit().def.push_back(static_cast<std::uint32_t>(defs.size() - 1));
            f.routes.edit().handler.push_back(kNone);
            f.routes.edit().controller.push_back(intern(one.controller));
            f.routes.edit().action.push_back(intern(one.action));
            f.routes.edit().exact.push_back(one.exact ? 1 : 0);
        }
    }
    rows.own.push_back(first);
    rows.emitted.push_back(first);
    rows.emitted_count.push_back(static_cast<std::uint32_t>(defs.size()) - first);
}

void Collector::link_routes(FileFacts& f, const Rows& rows) {
    for (std::uint32_t i = 0; i < rows.kept.size(); ++i) {
        const auto* route = rows.kept[i]->route;
        if (route == nullptr) {
            continue;
        }
        auto handler = kNone;
        for (const auto node : route->handlers) {
            if (const auto it = rows.by_node_span.find(span_key(node));
                it != rows.by_node_span.end()) {
                handler = rows.emitted[it->second];
            } else {
                refs_.push_back({RefContext::call, node});
            }
        }
        if (handler == kNone) {
            continue;
        }
        for (std::uint32_t k = 0; k < rows.emitted_count[i]; ++k) {
            const auto def = rows.emitted[i] + k;
            if (handler < def) { // an annotation is written in its method: beside it, not in it
                f.defs.parent[def] = f.defs.parent[handler];
            }
            f.routes.edit().def.push_back(def);
            f.routes.edit().handler.push_back(handler);
            f.routes.edit().controller.emplace_back();
            f.routes.edit().action.emplace_back();
            f.routes.edit().exact.push_back(1);
        }
    }
}

} // namespace ulsp::analysis::extract::detail
