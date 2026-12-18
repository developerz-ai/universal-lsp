#include "lookup.hpp"

#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "imports.hpp"
#include "paths.hpp"
#include "python_scopes.hpp"
#include "records.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {
using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

bool class_like(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type ||
           kind == DefKind::module;
}

// Several entries for one Ruby constant are a reopened module or class;
// Zeitwerk's file for the constant is its home.
void prefer_zeitwerk(const Workspace& ws, std::string_view constant, std::vector<SymRef>& refs) {
    if (refs.size() < 2) {
        return;
    }
    const auto homes = zeitwerk_files(constant, ws.files);
    std::vector<SymRef> kept;
    for (const auto r : refs) {
        if (std::ranges::find(homes, r.file) != homes.end()) {
            kept.push_back(r);
        }
    }
    if (kept.size() == 1) {
        refs = std::move(kept);
    }
}

} // namespace

bool member_kind(DefKind kind) noexcept {
    return kind == DefKind::method || kind == DefKind::field;
}

void Outcome::demote() {
    if (kind == Kind::resolved) {
        kind = Kind::candidates;
        provenance = Provenance::heuristic;
    }
}

Outcome Outcome::of(std::vector<SymRef> targets, Provenance certain) {
    Outcome o;
    std::ranges::sort(targets, {}, [](SymRef r) { return std::pair{r.file, r.def}; });
    targets.erase(std::ranges::unique(targets).begin(), targets.end());
    o.count = static_cast<std::uint32_t>(targets.size());
    if (targets.empty()) {
        return o;
    }
    if (targets.size() == 1) {
        o.kind = Kind::resolved;
        o.provenance = certain;
    } else if (targets.size() <= kCandidateCap) {
        o.kind = Kind::candidates;
        o.provenance = Provenance::heuristic;
    } else {
        o.kind = Kind::over_cap;
        targets.clear();
    }
    o.targets = std::move(targets);
    return o;
}

bool in_class(const extract::FileFacts& facts, std::uint32_t def) {
    const auto parent = facts.defs.parent[def];
    return parent != extract::kNone && class_like(facts.defs.kind[parent]) &&
           facts.defs.kind[parent] != DefKind::module;
}

bool in_namespace(const extract::FileFacts& facts, std::uint32_t def) {
    const auto parent = facts.defs.parent[def];
    return facts.language == "cpp" && parent != extract::kNone &&
           facts.defs.kind[parent] == DefKind::module;
}

bool accepts(RefContext context, DefKind kind) noexcept {
    switch (context) {
    case RefContext::call:
        return kind == DefKind::function || kind == DefKind::method || kind == DefKind::class_ ||
               kind == DefKind::macro || kind == DefKind::type;
    case RefContext::instantiate:
        // Java's `new Listener() { ... }` names an interface.
        return kind == DefKind::class_ || kind == DefKind::type || kind == DefKind::interface;
    case RefContext::type:
    case RefContext::inherit:
        return class_like(kind);
    case RefContext::decorate:
        return kind == DefKind::function || kind == DefKind::class_;
    case RefContext::constant:
        return class_like(kind) || kind == DefKind::constant;
    case RefContext::write:
        return kind == DefKind::variable || kind == DefKind::field || kind == DefKind::constant;
    case RefContext::read:
        return kind != DefKind::section && kind != DefKind::macro;
    case RefContext::import:
        break;
    }
    return false;
}

Lookup::Lookup(Workspace& ws, FileId file, const extract::FileFacts& facts, FlatSet<Sid>& consulted,
               std::vector<std::string>& stems)
    : ws_(ws), file_(file), self_(ws.records[file]), facts_(facts), consulted_(consulted),
      stems_(stems) {}

Lookup::~Lookup() = default;

CppLookup& Lookup::cpp() {
    if (cpp_ == nullptr) {
        cpp_ = std::make_unique<CppLookup>(*this);
    }
    return *cpp_;
}

Sid Lookup::consult(std::string_view text) {
    const auto sid = ws_.strings.intern(text);
    consulted_.insert(sid);
    return sid;
}

bool Lookup::visible_from(std::uint32_t scope, std::uint32_t enclosing) const {
    if (scope == extract::kNone) {
        return true;
    }
    for (auto p = enclosing; p != extract::kNone; p = facts_.defs.parent[p]) {
        if (p == scope) {
            return true;
        }
    }
    return false;
}

Outcome Lookup::resolve(std::uint32_t ref) {
    const auto& arity = facts_.cpp->arity;
    const auto call = std::ranges::lower_bound(arity.call, ref);
    passed_.reset();
    if (call != arity.call.end() && *call == ref) {
        passed_ = arity.passed[static_cast<std::size_t>(call - arity.call.begin())];
    }
    auto o = resolve_reference(ref);
    if (o.certain() && !takes_arguments(o.targets.front())) {
        o.demote(); // some overload this lookup did not see
    }
    if (self_.language == "swift") {
        limit_to_seen(o);
    }
    return o;
}

Outcome Lookup::resolve_reference(std::uint32_t ref) {
    const auto& refs = facts_.refs;
    const auto context = refs.context[ref];
    if (context == RefContext::import || refs.keyword_owner(ref) != nullptr) {
        return {}; // a keyword label binds through keyword_argument only
    }
    const auto text = facts_.str(refs.name[ref]), receiver = facts_.str(refs.receiver[ref]);
    at_ = refs.range[ref].bytes.begin;
    if (self_.language == "cpp" && cpp_unheard(consult(text))) {
        Outcome parked; // whatever the scopes and receivers say
        parked.kind = Outcome::Kind::parked;
        return parked;
    }
    if (!receiver.empty()) {
        // `x.level = v` is the call `x.level=(v)`, never the getter.
        const bool setter = self_.calls_setter(facts_, ref);
        const auto called =
            std::string(text) + std::string(setter ? self_.setter_suffix : std::string_view{});
        auto o =
            member(receiver, refs.receiver_is_path[ref] != 0, called,
                   setter ? RefContext::call : context, refs.enclosing[ref],
                   {.via = refs.receiver_via[ref], .text = facts_.str(refs.receiver_type[ref])});
        if (self_.language == "ruby") {
            ruby_class_call(receiver, o);
        }
        return o;
    }
    if (parameter_bound(text, context, refs.enclosing[ref])) {
        return {};
    }
    if (const auto dot = text.rfind('.'); self_.unseen_names == extract::UnseenNames::es_module &&
                                          context == RefContext::type &&
                                          dot != std::string_view::npos) {
        // `x: api.Store` is one reference, named by its whole path.
        return member(text.substr(0, dot), false, text.substr(dot + 1), context,
                      refs.enclosing[ref], {});
    }
    if (self_.language == "ruby" && context == RefContext::call) {
        if (const auto owner = owner_of(refs.enclosing[ref])) {
            const bool on_class = rec(file_).is_static(refs.enclosing[ref]);
            if (auto o = ruby_self_call(*owner, text, context, on_class);
                o.kind != Outcome::Kind::none) {
                return o;
            }
        }
    }
    if (self_.language == "cpp") {
        return cpp_bare(text, context, refs.enclosing[ref],
                        context == RefContext::call ? ref : extract::kNone);
    }
    return by_name(text, context, refs.enclosing[ref]);
}

Outcome Lookup::cpp_find_bare(std::string_view text, RefContext context, std::uint32_t enclosing,
                              std::uint32_t call) {
    auto found = cpp().unqualified(text, context, {.offset = at_, .enclosing = enclosing}, call);
    if (found.any()) {
        return cpp().outcome(std::move(found), context);
    }
    if (context == RefContext::read || context == RefContext::write) {
        Outcome parked; // a variable no table lists: never a same-named enumerator elsewhere
        parked.kind = Outcome::Kind::parked;
        return parked;
    }
    // Not in view: whoever the name alone suggests, and never for certain
    // unless it is this file's own.
    auto o = chain(text, context, enclosing);
    if (o.certain() &&
        (o.targets.front().file != file_ || cpp().excluded(o.targets.front(), at_))) {
        o.demote();
    }
    return o;
}

bool Lookup::reachable(const NameEntry& e) {
    if (!e.file_local || e.ref.file == file_) {
        return true;
    }
    const auto& there = rec(e.ref.file);
    // A header's internal-linkage definitions belong to whoever includes it.
    return there.header && e.family == self_.family &&
           cpp().unit().first(e.ref.file, 0).has_value() &&
           cpp().visible(e.ref.file, there.surface().defs.name_range[e.ref.def].bytes.end, at_);
}

bool Lookup::namespace_function(SymRef ref) const {
    const auto& record = rec(ref.file);
    const auto& facts = record.surface();
    if (record.language != "cpp" || !extract::cpp_out_of_line(facts.defs, ref.def)) {
        return false;
    }
    const auto name = facts.str(facts.defs.qualified_name[ref.def]);
    const auto owner = ws_.strings.find(cpp_parent(name));
    return owner && ws_.names.is_namespace(*owner);
}

Outcome Lookup::by_name(std::string_view text, RefContext context, std::uint32_t enclosing) {
    if (elixir_module_name(text)) {
        return elixir_named(elixir_module(text, enclosing), context);
    }
    return self_.language == "cpp" ? cpp_bare(text, context, enclosing, extract::kNone)
                                   : chain(text, context, enclosing);
}

Outcome Lookup::chain(std::string_view text, RefContext context, std::uint32_t enclosing) {
    if (self_.language == "rust") {
        return rust_outcome(rust_visible(text, context, enclosing));
    }
    const auto name = consult(text);
    if (auto o = local(name, context, enclosing); o.kind != Outcome::Kind::none) {
        return o;
    }
    if (self_.implicit_self && enclosing != extract::kNone) {
        // `double Circle::area() { return scale(); }`: a bare member of the
        // owner, declared in another file (the header), or one it inherits.
        // A base is itself looked up by name: asking for the owner's members
        // to find a type of this file would recurse into that lookup.
        const bool names_type = context == RefContext::type || context == RefContext::inherit;
        if (const auto owner = owner_of(enclosing);
            owner && (owner->file != file_ || !names_type)) {
            if (auto found = member_of(*owner, text, context, 0); !found.empty()) {
                return ruby_maybe_past(*owner, text, context, enclosing, std::move(found));
            }
        }
    }
    if (self_.language == "swift") {
        if (auto o = swift_module(name, context); o.kind != Outcome::Kind::none) {
            return o;
        }
    }
    if (auto o = imported(name, text, context, enclosing); o.kind != Outcome::Kind::none) {
        return o;
    }
    if (auto o = same_module(name, context); o.kind != Outcome::Kind::none) {
        return o;
    }
    if (auto o = nested(text, context, enclosing); o.kind != Outcome::Kind::none) {
        return o;
    }
    return global(name, context, false, false, enclosing);
}

Outcome Lookup::local(Sid name, RefContext context, std::uint32_t enclosing) {
    const auto rows = self_.by_name.find(name);
    if (rows.empty()) {
        return {};
    }
    const auto& defs = facts_.defs;
    int best_depth = -1;
    std::vector<SymRef> best;
    for (const auto d : rows) {
        const auto kind = defs.kind[d];
        const auto parent = defs.parent[d];
        if (!accepts(context, kind)) {
            continue;
        }
        if (member_kind(kind)) {
            // A method is reached bare only from inside its class, and only
            // where the language has an implicit receiver.
            if (parent == extract::kNone || !self_.implicit_self) {
                continue;
            }
            if (self_.language == "ruby" && owner_of(enclosing) != SymRef{file_, parent}) {
                continue; // a class does not see the methods of the one around it
            }
        }
        if (!visible_from(parent, enclosing) ||
            (self_.language == "python" &&
             python_class_skipped(defs, enclosing, [&](std::uint32_t p) { return p == parent; }))) {
            continue;
        }
        int depth = 0;
        for (auto p = parent; p != extract::kNone; p = defs.parent[p]) {
            ++depth;
        }
        if (depth > best_depth) {
            best.clear();
            best_depth = depth;
        }
        if (depth == best_depth) {
            best.push_back({file_, d});
        }
    }
    return Outcome::of(std::move(best), Provenance::resolved);
}

Outcome Lookup::same_module(Sid name, RefContext context) {
    // A package is a directory in Go and the JVM languages: its files share
    // one namespace without importing each other.
    if (!self_.directory_package) {
        return {};
    }
    std::vector<SymRef> found;
    for (const auto f : ws_.files.in_dir(paths::dirname(ws_.files.path(file_)))) {
        const auto& r = rec(f);
        if (f == file_ || !r.live || r.family != self_.family) {
            continue;
        }
        if (const auto rows = r.exports.find(name); !rows.empty()) {
            for (const auto d : rows) {
                ++ws_.candidates_examined;
                if (accepts(context, r.surface().defs.kind[d]) &&
                    !member_kind(r.surface().defs.kind[d])) {
                    found.push_back({f, d});
                }
            }
        }
    }
    return Outcome::of(std::move(found), Provenance::resolved);
}

Outcome Lookup::nested(std::string_view text, RefContext context, std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    bool innermost = true; // the one class whose methods a bare Ruby name reaches
    for (auto scope = enclosing; scope != extract::kNone; scope = defs.parent[scope]) {
        if (!class_like(defs.kind[scope]) ||
            (self_.language == "python" &&
             python_class_skipped(defs, enclosing, [&](std::uint32_t p) { return p == scope; }))) {
            continue; // a method does not see its class body's names bare
        }
        std::string q(facts_.str(defs.qualified_name[scope]));
        q += self_.sep;
        q += text;
        const auto qsid = ws_.strings.find(q);
        // PHP has no bare call of a method: `count($x)` in a class is never
        // its own `count`. Other languages (Solidity, Dart) do.
        const bool own = self_.language != "php" &&
                         (std::exchange(innermost, false) || self_.language != "ruby");
        if (!qsid) {
            continue;
        }
        std::vector<SymRef> found;
        for (const auto& e : ws_.names.by_qname(*qsid)) {
            ++ws_.candidates_examined;
            if (e.family == self_.family && reachable(e) && accepts(context, e.kind) &&
                (own || !member_kind(e.kind))) {
                found.push_back(e.ref);
            }
        }
        if (self_.language == "ruby") {
            prefer_zeitwerk(ws_, q, found);
        }
        if (auto o = Outcome::of(std::move(found), Provenance::resolved);
            o.kind != Outcome::Kind::none) {
            return o;
        }
    }
    return {};
}

Outcome Lookup::global(Sid name, RefContext context, bool member, bool instance_only,
                       std::uint32_t enclosing) {
    const auto entries = ws_.names.by_name(name);
    Outcome o;
    if (entries.empty()) {
        o.kind = Outcome::Kind::parked;
        return o;
    }
    // Bounded work per reference whatever the bucket size: a name defined
    // hundreds of times is over the cap before any entry is inspected.
    if (entries.size() > std::size_t{4} * kCandidateCap) {
        o.kind = Outcome::Kind::over_cap;
        o.count = static_cast<std::uint32_t>(entries.size());
        return o;
    }
    std::vector<SymRef> found;
    bool certain = true;
    for (const auto& e : entries) {
        ++ws_.candidates_examined;
        if (e.family != self_.family || !e.global || !reachable(e) || !accepts(context, e.kind)) {
            continue;
        }
        if (member_kind(e.kind) != member && !(member && e.kind == DefKind::function)) {
            continue; // bare names never land on members; `x.m` lands on members or functions
        }
        if (member && self_.members_only &&
            ((e.kind == DefKind::function && !in_class(rec(e.ref.file).surface(), e.ref.def)) ||
             namespace_function(e.ref))) {
            continue; // C++ `x.f()` / `x->f()` is a member: never a free function
        }
        if (!member && context == RefContext::call && self_.language == "cpp" &&
            cpp().unit().complete() && in_namespace(rec(e.ref.file).surface(), e.ref.def)) {
            continue; // the whole unit was searched: no scope of the call shows it
        }
        if (instance_only && rec(e.ref.file).is_static(e.ref.def)) {
            continue;
        }
        const auto reach = member ? Reach::yes : unseen(e, enclosing);
        if (reach == Reach::no) {
            continue;
        }
        certain = certain && reach == Reach::yes;
        found.push_back(e.ref);
    }
    if (self_.language == "ruby") {
        prefer_zeitwerk(ws_, ws_.strings.str(name), found);
    }
    certain = cpp_entities(found) || certain;
    o = Outcome::of(std::move(found), Provenance::name_unique);
    if (!certain && o.certain()) {
        o.demote();
    }
    if (o.kind == Outcome::Kind::none) {
        o.kind = Outcome::Kind::parked;
    } else if (member && o.kind == Outcome::Kind::resolved) {
        // A unique name behind an untyped receiver is still a guess.
        o.kind = Outcome::Kind::candidates;
        o.provenance = Provenance::heuristic;
    }
    return o;
}

Outcome Lookup::csharp_alias_member(Sid receiver_sid, std::string_view receiver,
                                    std::string_view name, RefContext context,
                                    std::uint32_t enclosing) {
    if (self_.imports_by_name.find(receiver_sid).empty()) {
        return {}; // a type by its own name: an instance, or the type itself
    }
    auto alias = imported(receiver_sid, receiver, RefContext::type, enclosing);
    if (!alias.found()) {
        return alias;
    }
    std::vector<SymRef> found;
    for (const auto owner : alias.targets) {
        auto members = member_of(owner, name, context, 0, true);
        found.insert(found.end(), members.begin(), members.end());
    }
    auto result = Outcome::of(std::move(found), alias.provenance);
    if (result.kind == Outcome::Kind::none) {
        result.kind = Outcome::Kind::parked;
    } else if (alias.kind == Outcome::Kind::candidates && result.certain()) {
        // One surviving member cannot disambiguate the alias's owner.
        result.kind = Outcome::Kind::candidates;
    }
    return result;
}

} // namespace ulsp::analysis::resolve
