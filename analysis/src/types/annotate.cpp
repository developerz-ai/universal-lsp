#include "analysis/types/annotate.hpp"

#include <algorithm>

namespace ulsp::analysis::types {
namespace {

std::uint64_t key(extract::Span s) {
    return (std::uint64_t{s.begin} << 32U) | s.end;
}

/// The `TypeRules::mutating` row of `type` lists `method`.
bool changes_in_place(const TypeRules& rules, std::string_view type, std::string_view method) {
    return std::ranges::any_of(rules.mutating, [&](const MutatingRule& m) {
        return m.type == type && std::ranges::find(m.methods, method) != m.methods.end();
    });
}

/// `self.lines.append(l)` with `lines` of a value type whose `append` changes it in
/// place: the read of `lines` is a write. Proven three ways, or left a read: the
/// call's receiver has that type, the receiver is that very member read (the same
/// term, not a copy of it in a variable), and only `.`, `?` or `!` stand between
/// the two names.
void mutations(const FileTypes& types, extract::FileFacts& facts, std::string_view source) {
    if (types.rules().mutating.empty()) {
        return;
    }
    FlatMap<std::uint64_t, const Site*> receivers;
    FlatMap<TermId, const Site*> members;
    for (const auto& s : types.sites()) {
        if (s.kind == SiteKind::receiver) {
            receivers.emplace(key(s.span), &s);
        } else if (s.kind == SiteKind::member) {
            members.emplace(s.origin, &s);
        }
    }
    auto& refs = facts.refs;
    FlatMap<std::uint64_t, std::uint32_t> reads;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] == extract::RefContext::read) {
            reads.emplace(key(refs.range[r].bytes), r);
        }
    }
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] != extract::RefContext::call ||
            refs.receiver_via[r] != extract::TypeVia::type ||
            !changes_in_place(types.rules(), facts.str(refs.receiver_type[r]),
                              facts.str(refs.name[r]))) {
            continue;
        }
        const auto call = refs.range[r].bytes;
        const auto receiver = receivers.find(key(call));
        if (receiver == receivers.end()) {
            continue;
        }
        const auto member = members.find(receiver->second->origin);
        if (member == members.end() || member->second->span.end > call.begin) {
            continue;
        }
        const auto between =
            source.substr(member->second->span.end, call.begin - member->second->span.end);
        if (between.find_first_not_of(".?! \t\r\n") != std::string_view::npos) {
            continue;
        }
        if (const auto read = reads.find(key(member->second->span)); read != reads.end()) {
            refs.context[read->second] = extract::RefContext::write;
        }
    }
}

/// `self.cache["a"] = 1` with `cache` proven of a class this file declares: the
/// subscript's setter runs on the object the property holds, which is read, not
/// written. A class of another file is no type this file tells from a struct, so
/// that write stays (facts.scm: arrays and dictionaries are values).
void reference_subscripts(const FileTypes& types, extract::FileFacts& facts,
                          std::string_view source) {
    StringMap<bool> classes;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.kind[d] == extract::DefKind::class_) {
            classes.emplace(std::string(facts.str(facts.defs.name[d])), true);
            classes.emplace(std::string(facts.str(facts.defs.qualified_name[d])), true);
        }
    }
    if (classes.empty()) {
        return;
    }
    FlatMap<std::uint64_t, const Site*> values; // the property's own type, at its name
    for (const auto& s : types.sites()) {
        if ((s.kind == SiteKind::member || s.kind == SiteKind::name) && types.readable(s)) {
            values.emplace(key(s.span), &s);
        }
    }
    auto& refs = facts.refs;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        const auto span = refs.range[r].bytes;
        if (refs.context[r] != extract::RefContext::write) {
            continue;
        }
        const auto after = source.find_first_not_of("?! \t\r\n", span.end);
        if (after == std::string_view::npos || source[after] != '[') {
            continue;
        }
        const auto site = values.find(key(span));
        if (site != values.end() && classes.contains(types.nominal_name(site->second->type))) {
            refs.context[r] = extract::RefContext::read;
        }
    }
}

} // namespace

void annotate(const FileTypes& types, extract::FileFacts& facts, std::string_view source) {
    if (types.exhausted()) {
        return; // nothing is trusted: the columns stay empty
    }
    FlatMap<std::uint64_t, const Site*> receivers;
    FlatMap<std::uint64_t, const Site*> defs;
    for (const auto& s : types.sites()) {
        if (!types.readable(s)) {
            continue;
        }
        if (s.kind == SiteKind::receiver || s.kind == SiteKind::undecided) {
            receivers.emplace(key(s.span), &s);
        } else if (s.kind == SiteKind::def_type) {
            defs.emplace(key(s.span), &s);
        }
    }
    StringMap<extract::StrRef> added;
    auto add = [&](std::string_view text) {
        if (const auto it = added.find(text); it != added.end()) {
            return it->second;
        }
        const extract::StrRef ref{.offset = static_cast<std::uint32_t>(facts.strings.size()),
                                  .length = static_cast<std::uint32_t>(text.size())};
        facts.strings.append(text);
        added.emplace(std::string(text), ref);
        return ref;
    };
    auto& refs = facts.refs;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.receiver[r].length == 0 || refs.receiver_is_path[r] != 0) {
            continue;
        }
        const auto it = receivers.find(key(refs.range[r].bytes));
        if (it != receivers.end() && it->second->kind == SiteKind::undecided) {
            refs.receiver_type[r] = add(extract::kUndecided);
            refs.receiver_via[r] = extract::TypeVia::type;
            continue;
        }
        if (it == receivers.end() || types.null_answers(it->second->type)) {
            continue;
        }
        if (const auto name = types.nominal_name(it->second->type); !name.empty()) {
            refs.receiver_type[r] = add(name);
            refs.receiver_via[r] = extract::TypeVia::type;
        } else if (const auto callee = types.external_callee(it->second->type); !callee.empty()) {
            refs.receiver_type[r] = add(callee);
            refs.receiver_via[r] = extract::TypeVia::call_result;
        } else if (const auto path = types.foreign_path(it->second->type); !path.empty()) {
            refs.receiver_type[r] = add(path);
            refs.receiver_via[r] = extract::TypeVia::member_path;
        }
    }
    auto& d = facts.defs;
    for (std::uint32_t i = 0; i < d.size(); ++i) {
        const auto it = defs.find(key(d.name_range[i].bytes));
        if (it == defs.end() || types.null_answers(it->second->type)) {
            continue; // what is called on it may be nil's
        }
        // A constant is made once, by the class whose body writes it.
        if (types.is_self(it->second->type) && d.kind[i] != extract::DefKind::constant) {
            d.type[i] = add(extract::kSelfType);
        } else if (const auto name = types.nominal_name(it->second->type); !name.empty()) {
            d.type[i] = add(name);
        } else if (const auto path = types.foreign_path(it->second->type); !path.empty()) {
            d.type[i] = add(path); // another file's members: the resolver walks them
        }
    }
    mutations(types, facts, source);
    reference_subscripts(types, facts, source);
}

} // namespace ulsp::analysis::types
