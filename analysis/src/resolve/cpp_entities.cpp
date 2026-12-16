#include "cpp_entities.hpp"

#include "cpp_lookup.hpp"

#include <algorithm>
#include <optional>
#include <tuple>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
namespace shape = extract::cpp_shape;

struct Row {
    /// kUnknownParameters when an `#if` or a C `f()` leaves them open.
    std::uint32_t parameters;
    std::uint8_t shape;
};

/// Empty when the file's syntax does not say.
std::optional<Row> row_of(const Workspace& ws, SymRef ref) {
    const auto& arity = ws.records[ref.file].surface().cpp->arity;
    const auto at = std::ranges::lower_bound(arity.function, ref.def);
    if (at == arity.function.end() || *at != ref.def) {
        return std::nullopt;
    }
    const auto i = static_cast<std::size_t>(at - arity.function.begin());
    return Row{arity.parameters[i], arity.shape[i]};
}

/// The function `ref` and every other row of it, definition first; empty when
/// the rows do not prove which are one.
std::vector<SymRef> entity(const Workspace& ws, SymRef ref) {
    const auto& record = ws.records[ref.file];
    const auto self = row_of(ws, ref);
    if (!self || self->parameters == extract::kUnknownParameters) {
        return {};
    }
    const bool local = record.surface().defs.visibility[ref.def] == extract::Visibility::file;
    std::vector<SymRef> out;
    bool defined = false;
    for (const auto& e : ws.names.by_qname(record.def_qname[ref.def])) {
        // `void ns::f() {}` is tagged a method: function and method are one kind here.
        if (e.family != record.family || !e.global || e.file_local != local ||
            (local && e.ref.file != ref.file) ||
            (e.kind != DefKind::function && e.kind != DefKind::method)) {
            continue;
        }
        const auto other = row_of(ws, e.ref);
        const bool body = other && (other->shape & shape::body) != 0;
        if (!other || (body && other->parameters == extract::kUnknownParameters)) {
            return {}; // it may be a second definition
        }
        if (((other->shape ^ self->shape) & shape::internal) != 0 ||
            ((other->shape & shape::internal) != 0 && e.ref.file != ref.file)) {
            continue;
        }
        if (other->parameters != self->parameters ||
            (other->shape & shape::templated) != (self->shape & shape::templated)) {
            continue;
        }
        // Two templates of one name in one file differ by a head not compared here.
        const bool twice =
            (other->shape & shape::templated) != 0 && !body &&
            std::ranges::any_of(out, [&](SymRef o) {
                return o.file == e.ref.file && (row_of(ws, o)->shape & shape::body) == 0;
            });
        if ((body && defined) || twice) {
            return {};
        }
        defined = defined || body;
        out.insert(body ? out.begin() : out.end(), e.ref);
    }
    return out;
}

} // namespace

void merge_cpp_entities(const Workspace& ws, FileId root, std::vector<SymRef>& targets) {
    if (targets.size() < 2) {
        return;
    }
    const auto order = [&](SymRef t) {
        const auto row = row_of(ws, t);
        const bool body = row && (row->shape & shape::body) != 0;
        return std::tuple{t.file != root, body, ws.files.path(t.file), t.def};
    };
    std::ranges::sort(targets, {}, order);
    for (std::size_t i = 0; i < targets.size(); ++i) {
        const auto same = entity(ws, targets[i]);
        targets.erase(
            std::remove_if(targets.begin() + static_cast<std::ptrdiff_t>(i) + 1, targets.end(),
                           [&](SymRef t) { return std::ranges::find(same, t) != same.end(); }),
            targets.end());
    }
}

bool Lookup::cpp_entities(std::vector<SymRef>& targets) {
    if (self_.language != "c" && self_.language != "cpp") {
        return false;
    }
    bool declared = false;
    if (self_.language == "c") { // C++ has its own lookup through includes
        const auto shown = [&](SymRef t) {
            return cpp().visible(t.file, rec(t.file).surface().defs.name_range[t.def].bytes.end,
                                 at_);
        };
        declared = std::ranges::any_of(targets, shown);
        if (declared) {
            std::erase_if(targets, [&](SymRef t) { return !shown(t); });
        }
    }
    merge_cpp_entities(ws_, file_, targets);
    return declared;
}

void cpp_definition_edges(const Workspace& ws, FileId file, FlatSet<Sid>& consulted,
                          std::vector<ResolvedEdge>& out) {
    const auto& record = ws.records[file];
    const auto& arity = record.surface().cpp->arity;
    for (std::size_t i = 0; i < arity.function.size(); ++i) {
        const SymRef self{file, arity.function[i]};
        if ((arity.shape[i] & shape::body) == 0) {
            continue;
        }
        consulted.insert(record.def_qname[self.def]);
        for (const auto declaration : entity(ws, self)) {
            if (declaration != self) {
                out.push_back({.from_def = self.def,
                               .to = declaration,
                               .kind = graph::EdgeKind::defines,
                               .provenance = graph::Provenance::resolved,
                               .candidates = 0});
            }
        }
    }
}

} // namespace ulsp::analysis::resolve
