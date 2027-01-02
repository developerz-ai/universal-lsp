#include "outcome.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "records.hpp"

#include <algorithm>
#include <array>
#include <tuple>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

std::vector<SymRef> in_own_order(Workspace& ws, std::vector<SymRef> targets) {
    const auto before = [&](SymRef a, SymRef b) {
        if (a.file != b.file) {
            return ws.files.path(a.file) < ws.files.path(b.file);
        }
        if (a.def == extract::kNone || b.def == extract::kNone) { // the file itself is the first
            return a.def != b.def && a.def == extract::kNone;
        }
        const auto& facts = ws.records[a.file].surface();
        const auto place = [&](std::uint32_t def) {
            return std::tuple{facts.str(facts.defs.qualified_name[def]), facts.defs.kind[def], def};
        };
        return place(a.def) < place(b.def);
    };
    if (targets.size() > 1) {
        std::ranges::sort(targets, before);
    }
    return targets;
}

void Outcome::demote() {
    closed = false;
    in_doubt = true;
    if (kind == Kind::resolved) {
        kind = Kind::candidates;
        provenance = Provenance::heuristic;
    }
}

Outcome Outcome::of(std::vector<SymRef> targets, Provenance certain) {
    Outcome o;
    const auto place = [](SymRef r) { return std::pair{r.file, r.def}; };
    if (!std::ranges::is_sorted(targets, {}, place)) { // one file's are in order already
        std::ranges::sort(targets, {}, place);
    }
    targets.erase(std::ranges::unique(targets).begin(), targets.end());
    o.count = static_cast<std::uint32_t>(targets.size());
    o.alone = certain;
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

bool in_namespace(const extract::FileFacts& facts, std::uint32_t def) {
    const auto parent = facts.defs.parent[def];
    return facts.language == "cpp" && parent != extract::kNone &&
           facts.defs.kind[parent] == DefKind::module;
}

std::uint32_t seen_in(const extract::FileFacts& facts, std::uint32_t def) {
    const auto parent = facts.defs.parent[def];
    const bool constructor =
        facts.defs.kind[def] == DefKind::enum_member &&
        (facts.language == "haskell" || facts.language == "ocaml" || facts.language == "elm");
    return constructor && parent != extract::kNone ? facts.defs.parent[parent] : parent;
}

std::optional<Nearness> nearness(const extract::FileFacts& facts, std::uint32_t def,
                                 std::uint32_t at) {
    const bool elsewhere = facts.language == "rust" || c_family(facts.language);
    const auto block = elsewhere ? extract::Span{} : facts.block_of(def);
    if (block.empty() ? !extract::given_alone(facts, def).empty()
                      : at < block.begin || at >= block.end) {
        return std::nullopt;
    }
    int depth = 0;
    for (auto p = facts.defs.parent[def]; p != extract::kNone; p = facts.defs.parent[p]) {
        ++depth;
    }
    return Nearness{depth, block.begin};
}

bool accepts(RefContext context, DefKind kind, Reading reading) noexcept {
    switch (context) {
    case RefContext::call:
        // An interface has nothing to call.
        return extract::callable(kind) || kind == DefKind::macro ||
               (extract::names_type(kind) && kind != DefKind::interface);
    case RefContext::instantiate:
        return extract::names_type(kind); // Java's `new Listener() { ... }`: an interface
    case RefContext::type:
    case RefContext::inherit:
        return extract::owns_members(kind);
    case RefContext::decorate: // Java's `@Override` names an annotation interface
        return kind == DefKind::function || extract::names_type(kind);
    case RefContext::association:
        return extract::names_type(kind);
    case RefContext::constant:
        return extract::owns_members(kind) || kind == DefKind::constant;
    case RefContext::write:
        return extract::holds_value(kind) && kind != DefKind::enum_member;
    case RefContext::read:
        return kind != DefKind::section && kind != DefKind::macro && kind != DefKind::route &&
               (reading == Reading::either ||
                extract::callable(kind) == (reading == Reading::method));
    case RefContext::macro:
        return kind == DefKind::macro;
    case RefContext::import:
        break;
    }
    return false;
}

bool accepts(std::string_view language, RefContext context, DefKind kind,
             Reading reading) noexcept {
    return accepts(context, kind, reading) ||
           (context == RefContext::call && kind == DefKind::interface && language == "go");
}

Reading reading_of(const extract::FileFacts& facts, std::uint32_t ref, std::string_view language) {
    const auto& refs = facts.refs;
    if (refs.context[ref] != RefContext::read) {
        return Reading::either;
    }
    const bool colons = refs.behind_colons(ref);
    if (language == "java") {
        return colons ? Reading::method : Reading::value;
    }
    return (language == "kotlin" && !colons) ||
                   (language == "php" && refs.receiver[ref].length != 0)
               ? Reading::value
               : Reading::either;
}

RefContext looked_for_as(const extract::Refs& refs, std::uint32_t ref,
                         extract::UnseenNames unseen_names) {
    const auto context = refs.context[ref];
    const bool script = unseen_names == extract::UnseenNames::es_module;
    const bool base =
        context == RefContext::inherit && refs.receiver[ref].length == 0 && refs.base_is_value(ref);
    if (script && (base || context == RefContext::instantiate)) {
        return RefContext::read;
    }
    return base ? RefContext::instantiate : context;
}

bool of_value(RefContext context) noexcept {
    return context == RefContext::call || context == RefContext::instantiate ||
           context == RefContext::read || context == RefContext::write ||
           context == RefContext::decorate;
}

/// `targets` of `o`, and as sure as it is.
static Outcome left_of(const Outcome& o, std::vector<SymRef> targets) {
    auto left = Outcome::of(std::move(targets), o.alone);
    left.closed = o.closed && !left.certain();
    if (o.in_doubt) {
        left.demote();
    }
    return left;
}

Outcome values_of(Workspace& ws, Outcome o) {
    const auto kind = [&](SymRef t) { return ws.records[t.file].surface().defs.kind[t.def]; };
    const auto type_alone = [&](SymRef t) {
        return t.def != extract::kNone && !extract::names_value(kind(t));
    };
    if (!o.found() || std::ranges::none_of(o.targets, type_alone)) {
        return o;
    }
    std::vector<SymRef> values;
    for (const auto target : o.targets) {
        if (!type_alone(target)) {
            values.push_back(target);
        } else if (const auto beside = constant_beside(ws.records[target.file], target.def)) {
            values.push_back({target.file, *beside});
        }
    }
    return values.empty() ? o : left_of(o, std::move(values));
}

Outcome meant_as(Workspace& ws, Outcome o, RefContext context) {
    if (of_value(context)) {
        o = values_of(ws, std::move(o));
    }
    const auto space = [&](SymRef t) {
        return t.def != extract::kNone &&
               ws.records[t.file].surface().defs.kind[t.def] == DefKind::module;
    };
    const bool no_space = context == RefContext::type || context == RefContext::inherit ||
                          context == RefContext::instantiate;
    if (!no_space || !o.found() || std::ranges::none_of(o.targets, space)) {
        return o;
    }
    auto others = o.targets;
    std::erase_if(others, space);
    return others.empty() ? Outcome::park() : left_of(o, std::move(others));
}

Outcome base_of(Workspace& ws, Outcome o, bool value) {
    if (value) {
        o = values_of(ws, std::move(o));
    }
    if (const auto base = value ? o.definition() : std::nullopt) {
        if (const auto made = made_by(ws.records[base->file], base->def)) {
            o.targets.front().def = *made;
        }
    }
    return meant_as(ws, std::move(o), RefContext::inherit);
}

std::optional<SymRef> getter_of(Workspace& ws, std::span<const SymRef> found, bool of_class) {
    const auto first = found.front();
    if (first.def == extract::kNone) {
        return std::nullopt;
    }
    const auto& record = ws.records[first.file];
    const auto& defs = record.surface().defs;
    const auto beside = [&](SymRef t) {
        return t.file == first.file && t.def != extract::kNone &&
               defs.parent[t.def] == defs.parent[first.def];
    };
    if (!std::ranges::all_of(found, beside)) {
        return std::nullopt; // members of several types: whose is read is not told
    }
    for (const auto row : record.by_name.find(record.def_name[first.def])) {
        if (beside({first.file, row}) && record.is_static(row) == of_class &&
            (defs.modifiers[row] & extract::modifier::getter) != 0) {
            return SymRef{first.file, row};
        }
    }
    return std::nullopt;
}

bool may_hold_function(DefKind kind) noexcept {
    return extract::holds_value(kind) && kind != DefKind::enum_member;
}

bool constructor_unmeant(const FileRecord& r, std::uint32_t def, RefContext context) {
    if (!r.constructors_as_type ||
        (context != RefContext::read && !(context == RefContext::call && r.language == "csharp"))) {
        return false;
    }
    const auto& facts = r.surface();
    const auto& defs = facts.defs;
    if (defs.kind[def] != DefKind::method) {
        return false;
    }
    const auto around = defs.parent[def];
    if (around != extract::kNone && extract::names_type(defs.kind[around])) {
        return r.def_name[def] == r.def_name[around];
    }
    // C++ `file::file(int a) {}`, outside the class: its qualified name has that.
    std::string twice(facts.str(defs.name[def]));
    twice += std::string(r.sep) + twice;
    const auto whole = facts.str(defs.qualified_name[def]);
    return whole == twice || whole.ends_with(std::string(r.sep) + twice);
}

bool cpp_accepts(RefContext context, DefKind kind) noexcept {
    return kind != DefKind::macro &&
           (accepts(context, kind) || (context == RefContext::call && may_hold_function(kind)));
}

bool holds_functions(std::string_view language) noexcept {
    constexpr std::array languages{
        std::string_view{"python"}, std::string_view{"go"},     std::string_view{"javascript"},
        std::string_view{"lua"},    std::string_view{"swift"},  std::string_view{"typescript"},
        std::string_view{"tsx"},    std::string_view{"kotlin"}, std::string_view{"csharp"}};
    return std::ranges::find(languages, language) != languages.end();
}

bool makes_by_call(std::string_view language) noexcept {
    return language == "python" || language == "kotlin" || language == "swift" || language == "go";
}

bool names_constants_whole(std::string_view language) noexcept {
    return language == "java" || language == "php" || holds_functions(language);
}

} // namespace ulsp::analysis::resolve
