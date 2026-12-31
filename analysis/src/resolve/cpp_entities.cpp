#include "cpp_entities.hpp"

#include "cpp_lookup.hpp"

#include <algorithm>
#include <compare>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;

namespace {

namespace shape = extract::cpp_shape;

struct Row {
    /// Of a class or an enum, declared any number of times too.
    bool type;
    /// kUnknownParameters when an `#if` or a C `f();` leaves them open.
    extract::CppTypes parameters;
    std::uint8_t least;
    std::uint8_t most;
    std::uint8_t shape;
};

/// What makes two rows of one qualified name the same function or variable.
struct Key {
    /// The file it is internal to.
    FileId file;
    bool local;
    bool type;
    extract::CppTypes parameters;

    auto operator<=>(const Key&) const = default;
};

struct Member {
    Key key;
    /// Not defined here.
    bool declared;
    /// `void setup();` of C, whose parameters are unknown, or a definition that it may be of.
    bool open;
    SymRef ref;
};

/// The rows of one name, those of one function side by side.
class Members {
public:
    void add(Member member) { rows_.push_back(member); }

    void group(Workspace& ws) {
        if (rows_.size() > 1) {
            join_spellings(ws);
            join_open();
        }
        std::ranges::stable_sort(rows_, {},
                                 [](const Member& m) { return std::tuple{m.key, m.declared}; });
    }

    std::span<const Member> rows() const noexcept { return rows_; }

    /// Those of `ref`, whose own key is `key`, the definition first; empty when it has none,
    /// or two.
    std::span<const Member> defined_once(SymRef ref, Key key) const {
        if (const auto at = joined_.find({ref.file, ref.def}); at != joined_.end()) {
            key.parameters = at->second;
        }
        const auto same = std::ranges::equal_range(rows_, key, {}, &Member::key);
        if (same.empty() || same[0].declared || (same.size() > 1 && !same[1].declared)) {
            return {};
        }
        return same;
    }

private:
    /// The rows that differ only in what stands in front of the types' names, and are of a
    /// function with no other half as they are written.
    struct Halves {
        std::vector<Member*> declared;
        std::vector<Member*> bodies;
    };

    /// `void put(shop::Row);` and `void put(Row) {}`. Which type `Row` is here is not looked up: a
    /// definition has a declaration, and this is the only one left that it may have
    /// (cpp_alike). Of two on either side nothing is known.
    void join_spellings(Workspace& ws) {
        std::map<Key, std::pair<bool, bool>> halves; // declared, and written out
        for (const auto& m : rows_) {
            (m.declared ? halves[m.key].first : halves[m.key].second) = true;
        }
        std::map<Key, Halves> alone; // by the types' names
        for (auto& m : rows_) {
            if (const auto& [declared, body] = halves[m.key]; !m.key.type && declared != body) {
                auto names = m.key;
                names.parameters = extract::cpp_bare(m.key.parameters);
                (m.declared ? alone[names].declared : alone[names].bodies).push_back(&m);
            }
        }
        for (const auto& [names, of] : alone) {
            if (of.bodies.size() != 1 || of.declared.empty() ||
                !of_one(ws, *of.bodies.front(), of.declared)) {
                continue;
            }
            for (auto* const m : of.declared) {
                m->key.parameters = of.bodies.front()->key.parameters;
                joined_[{m->ref.file, m->ref.def}] = m->key.parameters;
            }
        }
    }

    /// Whether `body` has to have a declaration elsewhere, and `declared` are all of one that it
    /// may be: in its class, or, of a function, in a file other than its own. Written in a class
    /// or a header, it needs none.
    static bool of_one(Workspace& ws, const Member& defined, const std::vector<Member*>& declared) {
        const auto body = defined.ref;
        const auto parameters = defined.key.parameters;
        const auto member = [&](SymRef ref) {
            return in_class(ws.records[ref.file].surface(), ref.def);
        };
        const bool of_class = member(declared.front()->ref);
        return !member(body) && (of_class || !ws.records[body.file].header) &&
               extract::cpp_alike(parameters, declared.front()->key.parameters) &&
               std::ranges::all_of(declared, [&](const Member* m) {
                   return m->key.parameters == declared.front()->key.parameters &&
                          member(m->ref) == of_class && (of_class || m->ref.file != body.file);
               });
    }

    /// `void setup();` of C says nothing of what it takes: it is of the one definition that it may
    /// be of, wherever its name is seen.
    void join_open() {
        const auto seen = [](const Member& m) { return std::pair{m.key.file, m.key.local}; };
        std::map<std::pair<FileId, bool>, std::vector<extract::CppTypes>> bodies;
        for (const auto& m : rows_) {
            if (m.open && !m.declared) {
                bodies[seen(m)].push_back(m.key.parameters);
            }
        }
        for (auto& m : rows_) {
            if (!m.open || !m.declared) {
                continue;
            }
            if (const auto of = bodies.find(seen(m));
                of != bodies.end() && of->second.size() == 1) {
                m.key.parameters = of->second.front();
                joined_[{m.ref.file, m.ref.def}] = m.key.parameters;
            }
        }
    }

    std::vector<Member> rows_;
    /// The rows joined to a definition that says its parameters another way, by those of that.
    std::map<std::pair<FileId, std::uint32_t>, extract::CppTypes> joined_;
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
                   .least = 0,
                   .most = 0,
                   .shape = written_out(facts, ref.def) ? shape::body : std::uint8_t{0}};
    }
    const auto& arity = *facts.arity;
    const auto at = std::ranges::lower_bound(arity.function, ref.def);
    if (at == arity.function.end() || *at != ref.def) {
        return std::nullopt;
    }
    const auto i = static_cast<std::size_t>(at - arity.function.begin());
    return Row{.type = false,
               .parameters = arity.types(i),
               .least = arity.least[i],
               .most = arity.most[i],
               .shape = arity.shape[i]};
}

/// Member::open. A name of C has one function, whatever that takes, but `void setup();` declares
/// none of `(int n, ...)`: that has a parameter in front, and an old `setup(n) int n; {}` says
/// none. Where C++ defines it, one that takes something is an overload, which a header read as C
/// does not declare so.
bool left_open(Workspace& ws, SymRef ref, const Row& row) {
    const auto& record = ws.records[ref.file];
    const bool c = record.language == "c";
    if ((row.shape & shape::body) == 0) {
        return c && row.parameters == extract::kUnknownParameters && row.least == 0;
    }
    const bool variadic = row.least > 0 && row.most == extract::kAnyArity;
    return extract::callable(record.surface().defs.kind[ref.def]) &&
           (c ? !variadic : row.parameters == extract::cpp_no_parameters());
}

} // namespace

/// The C/C++ functions, variables or types of one qualified name: its rows read once, grouped.
class CppFunctions {
public:
    CppFunctions(Workspace& ws, SymRef any) : ws_(ws) {
        const auto& record = ws.records[any.file];

        struct Found {
            SymRef ref;
            bool local;
            Row row;
        };

        std::vector<Found> found;
        for (const auto& e : ws.names.by_qname(record.def_qname[any.def])) {
            if (e.family != record.family || !e.global || !(linked(e.kind) || tagged(e.kind))) {
                continue;
            }
            const auto row = row_of(ws, e.ref);
            const bool body = row && (row->shape & shape::body) != 0;
            if (!row || (body && row->parameters == extract::kUnknownParameters)) {
                open_.insert(ws.file_local(e) ? e.ref.file : anywhere);
                open_in_.insert(e.ref.file);
                continue;
            }
            if ((row->shape & shape::internal) != 0 || ws.file_local(e)) { // of C, of C++
                internal_in_.insert(linkage(e.ref, *row));
            }
            found.push_back({e.ref, ws.file_local(e), *row});
        }
        // `static void setup();` in a header, and `void setup(int n) {}` in the file of C that
        // includes it: what is defined there is static by that (C17, 6.2.2).
        const auto of_c = [&](const Found& each, std::uint8_t bits) {
            return !each.row.type && ws.records[each.ref.file].language == "c" &&
                   (each.row.shape & (shape::body | shape::internal)) == bits;
        };
        FlatSet<FileId> headers;
        for (const auto& each : found) {
            if (of_c(each, shape::internal) && ws.records[each.ref.file].header) {
                headers.insert(each.ref.file);
            }
        }
        std::map<FileId, std::vector<const Found*>> bodies; // of each, by who includes it
        for (const auto& each : found) {
            if (headers.empty() || !of_c(each, shape::body)) {
                continue;
            }
            for (const auto& import : ws.records[each.ref.file].imports) {
                for (const auto header : import.targets) {
                    if (headers.contains(header) &&
                        (bodies[header].empty() || bodies[header].back() != &each)) {
                        bodies[header].push_back(&each);
                    }
                }
            }
        }
        for (const auto& [header, those] : bodies) {
            if (those.size() == 1) {
                defined_in_[header] = those.front()->ref.file;
                internal_in_.insert(linkage(those.front()->ref, those.front()->row));
            }
        }
        for (const auto& [ref, local, row] : found) {
            const bool declared = (row.shape & shape::body) == 0;
            const bool open = left_open(ws, ref, row);
            if (open || row.parameters != extract::kUnknownParameters) {
                members_.add({key(row, ref, local), declared, open, ref});
                in_file_.add({{ref.file, local, row.type, row.parameters}, declared, open, ref});
            }
        }
        members_.group(ws);
        in_file_.group(ws);
    }

    /// The function `ref` is, definition first; empty when the rows do not
    /// prove which are one: without a definition nothing joins them.
    std::span<const Member> of(SymRef ref) const {
        const auto row = row_of(ws_, ref);
        const bool local =
            ws_.records[ref.file].surface().defs.visibility[ref.def] == extract::Visibility::file;
        if (!row) {
            return {};
        }
        std::span<const Member> same;
        if (!open_.contains(local ? ref.file : anywhere)) {
            same = members_.defined_once(ref, key(*row, ref, local));
        }
        if (same.size() > 1 || open_in_.contains(ref.file)) {
            return same;
        }
        // Defined in two files, for two programs or behind a macro that says `static`: what
        // one of them both declares and defines is still one function there.
        const auto here = in_file_.defined_once(ref, {ref.file, local, row->type, row->parameters});
        return here.empty() ? same : here;
    }

    /// The types written out that `ref` sees, by whatever file.
    std::vector<SymRef> written(SymRef ref) const {
        std::vector<SymRef> out;
        for (const auto& m : members_.rows()) {
            if (m.key.type && !m.declared && (m.key.file == anywhere || m.key.file == ref.file)) {
                out.push_back(m.ref);
            }
        }
        return out;
    }

private:
    static constexpr FileId anywhere = extract::kNone;

    Key key(Row row, SymRef ref, bool local) const {
        if (const auto of = defined_in_.find(ref.file); !row.type && of != defined_in_.end()) {
            return {of->second, false, row.type, row.parameters};
        }
        const bool internal = !row.type && internal_in_.contains(linkage(ref, row));
        return {local || internal ? ref.file : anywhere, local, row.type, row.parameters};
    }

    /// What `static` in one declaration is said of: in C of the name, which has one function there,
    /// in C++ of the overload.
    std::pair<FileId, extract::CppTypes> linkage(SymRef ref, const Row& row) const {
        const bool c = ws_.records[ref.file].language == "c";
        return {ref.file, c ? extract::kUnknownParameters : row.parameters};
    }

    Workspace& ws_;
    Members members_;
    /// The same, each keyed by the file it is in.
    Members in_file_;
    /// Where a row may be a second definition of any of them: its file, or
    /// `anywhere`.
    FlatSet<FileId> open_;
    /// The files with such a row.
    FlatSet<FileId> open_in_;
    /// What one of its declarations says `static` of: it is that in all of them.
    std::set<std::pair<FileId, extract::CppTypes>> internal_in_;
    /// The headers of C that declare it `static`, by the one file that includes each and defines
    /// it.
    std::map<FileId, FileId> defined_in_;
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

bool cpp_one_function(Workspace& ws, SymRef a, SymRef b) {
    return std::ranges::any_of(functions_of(ws, a).of(a),
                               [&](const Member& m) { return m.ref == b; });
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
    const auto& arity = *facts.arity;
    const bool c = c_family(record.language); // else a shape says another thing (type_shape)
    for (std::size_t i = 0; c && i < arity.shape.size(); ++i) {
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
