#include "cpp_entities.hpp"

#include "cpp_lookup.hpp"

#include <algorithm>
#include <compare>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <tuple>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;

namespace {

namespace shape = extract::cpp_shape;

struct Row {
    /// Of a class or an enum, declared any number of times too.
    bool type;
    /// kUnknownParameters when an `#if` or a C `f()` leaves them open.
    std::uint32_t parameters;
    std::uint8_t shape;
};

/// What makes two rows of one qualified name the same function or variable.
struct Key {
    /// The file it is internal to.
    FileId file;
    bool local;
    bool type;
    std::uint32_t parameters;

    auto operator<=>(const Key&) const = default;
};

struct Member {
    Key key;
    /// Not defined here.
    bool declared;
    SymRef ref;
};

/// What may be declared here and defined elsewhere. `void ns::f() {}` is tagged a
/// method: function and method are one kind here.
bool linked(DefKind kind) {
    return extract::callable(kind) || kind == DefKind::variable || kind == DefKind::constant;
}

/// `class X;` in one place, `class X {` in another. An alias is never the half of anything.
bool tagged(DefKind kind) {
    return extract::names_type(kind) && kind != DefKind::type;
}

/// `class X {`, and a concept, which has no other form.
bool written_out(const extract::FileFacts& facts, std::uint32_t def) {
    return cpp_has_body(facts, def) || facts.defs.kind[def] == DefKind::interface;
}

/// Empty when the file's syntax does not say.
std::optional<Row> row_of(Workspace& ws, SymRef ref) {
    const auto& facts = ws.records[ref.file].surface();
    if (tagged(facts.defs.kind[ref.def])) {
        return Row{.type = true,
                   .parameters = extract::kUnknownParameters + 1,
                   .shape = written_out(facts, ref.def) ? shape::body : std::uint8_t{0}};
    }
    const auto& arity = facts.cpp->arity;
    const auto at = std::ranges::lower_bound(arity.function, ref.def);
    if (at == arity.function.end() || *at != ref.def) {
        return std::nullopt;
    }
    const auto i = static_cast<std::size_t>(at - arity.function.begin());
    return Row{.type = false, .parameters = arity.parameters[i], .shape = arity.shape[i]};
}

} // namespace

/// The C/C++ functions, variables or types of one qualified name: its rows read once, grouped.
class CppFunctions {
public:
    CppFunctions(Workspace& ws, SymRef any) : ws_(ws) {
        const auto& record = ws.records[any.file];
        for (const auto& e : ws.names.by_qname(record.def_qname[any.def])) {
            if (e.family != record.family || !e.global || !(linked(e.kind) || tagged(e.kind))) {
                continue;
            }
            const auto row = row_of(ws, e.ref);
            const bool body = row && (row->shape & shape::body) != 0;
            if (!row || (body && row->parameters == extract::kUnknownParameters)) {
                open_.insert(ws.file_local(e) ? e.ref.file : anywhere);
                open_in_.insert(e.ref.file);
            } else if (row->parameters != extract::kUnknownParameters) {
                const bool local = ws.file_local(e);
                members_.push_back({key(*row, e.ref, local), !body, e.ref});
                in_file_.push_back({{e.ref.file, local, row->type, row->parameters}, !body, e.ref});
            }
        }
        const auto grouped = [](const Member& m) { return std::tuple{m.key, m.declared}; };
        std::ranges::stable_sort(members_, {}, grouped);
        std::ranges::stable_sort(in_file_, {}, grouped);
    }

    /// The function `ref` is, definition first; empty when the rows do not
    /// prove which are one: without a definition nothing joins them.
    std::span<const Member> of(SymRef ref) const {
        const auto row = row_of(ws_, ref);
        const bool local =
            ws_.records[ref.file].surface().defs.visibility[ref.def] == extract::Visibility::file;
        if (!row || row->parameters == extract::kUnknownParameters) {
            return {};
        }
        if (!open_.contains(local ? ref.file : anywhere)) {
            if (const auto same = defined_once(members_, key(*row, ref, local)); !same.empty()) {
                return same;
            }
        }
        // Defined in two files, for two programs or behind a macro that says `static`: what
        // one of them both declares and defines is still one function there.
        return open_in_.contains(ref.file)
                   ? std::span<const Member>{}
                   : defined_once(in_file_, {ref.file, local, row->type, row->parameters});
    }

    /// The types written out that `ref` sees, by whatever file.
    std::vector<SymRef> written(SymRef ref) const {
        std::vector<SymRef> out;
        for (const auto& m : members_) {
            if (m.key.type && !m.declared && (m.key.file == anywhere || m.key.file == ref.file)) {
                out.push_back(m.ref);
            }
        }
        return out;
    }

private:
    static constexpr FileId anywhere = extract::kNone;

    /// The members of `key`, the definition first; empty when it has none, or two.
    static std::span<const Member> defined_once(const std::vector<Member>& members,
                                                const Key& key) {
        const auto same = std::ranges::equal_range(members, key, {}, &Member::key);
        if (same.empty() || same[0].declared || (same.size() > 1 && !same[1].declared)) {
            return {};
        }
        return same;
    }

    static Key key(Row row, SymRef ref, bool local) {
        const bool internal = (row.shape & shape::internal) != 0;
        return {local || internal ? ref.file : anywhere, local, row.type, row.parameters};
    }

    Workspace& ws_;
    std::vector<Member> members_;
    /// The same, each keyed by the file it is in.
    std::vector<Member> in_file_;
    /// Where a row may be a second definition of any of them: its file, or
    /// `anywhere`.
    FlatSet<FileId> open_;
    /// The files with such a row.
    FlatSet<FileId> open_in_;
};

namespace {

/// Each name is grouped once for a batch, whatever files ask.
const CppFunctions& functions_of(Workspace& ws, SymRef any) {
    auto& known = ws.cpp_functions[ws.records[any.file].def_qname[any.def]];
    if (!known) {
        known = std::make_shared<CppFunctions>(ws, any);
    }
    return *known;
}

} // namespace

void merge_cpp_entities(Workspace& ws, FileId root, std::vector<SymRef>& targets) {
    // Used above its definition, a function is shown by a header: it is this file's own. And
    // whoever names a class means the one that is written out, wherever that is.
    for (auto& t : targets) {
        const auto& facts = ws.records[t.file].surface();
        const auto kind = facts.defs.kind[t.def];
        if (tagged(kind)) {
            const auto type =
                written_out(facts, t.def) ? std::span<const Member>{} : functions_of(ws, t).of(t);
            t = type.empty() ? t : type[0].ref;
        } else if (t.file != root && linked(kind)) {
            const auto function = functions_of(ws, t).of(t);
            t = !function.empty() && function[0].ref.file == root ? function[0].ref : t;
        }
    }
    if (targets.size() < 2) {
        return;
    }
    const auto order = [&](SymRef t) {
        const auto row = row_of(ws, t);
        const bool body = row && (row->shape & shape::body) != 0;
        return std::tuple{t.file != root, body, ws.files.path(t.file), t.def};
    };
    std::ranges::sort(targets, {}, order);
    std::set<std::pair<FileId, std::uint32_t>> kept; // by the definition
    std::erase_if(targets, [&](SymRef t) {
        const auto function = functions_of(ws, t).of(t);
        return !function.empty() && !kept.emplace(function[0].ref.file, function[0].ref.def).second;
    });
}

std::vector<SymRef> cpp_written_out(Workspace& ws, SymRef declared) {
    const auto& facts = ws.records[declared.file].surface();
    return tagged(facts.defs.kind[declared.def]) && !written_out(facts, declared.def)
               ? functions_of(ws, declared).written(declared)
               : std::vector<SymRef>{};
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

void cpp_definition_edges(Workspace& ws, FileId file, FlatSet<Sid>& consulted,
                          std::vector<ResolvedEdge>& out) {
    const auto& record = ws.records[file];
    const auto& facts = record.surface();
    const auto declared = [&](SymRef self) {
        const auto name = record.def_qname[self.def];
        consulted.insert(name);
        if (ws.names.by_qname(name).size() < 2) {
            return;
        }
        for (const auto& m : functions_of(ws, self).of(self)) {
            if (m.ref != self) {
                out.push_back({.from_def = self.def,
                               .to = m.ref,
                               .kind = graph::EdgeKind::defines,
                               .provenance = graph::Provenance::resolved,
                               .candidates = 0});
            }
        }
    };
    const auto& arity = facts.cpp->arity;
    for (std::size_t i = 0; i < arity.function.size(); ++i) {
        if ((arity.shape[i] & shape::body) != 0) {
            declared({file, arity.function[i]});
        }
    }
    for (std::uint32_t d = 0; record.language == "cpp" && d < facts.defs.size(); ++d) {
        if (tagged(facts.defs.kind[d]) && cpp_has_body(facts, d) && !nested_in_body(facts, d)) {
            declared({file, d});
        }
    }
}

} // namespace ulsp::analysis::resolve
