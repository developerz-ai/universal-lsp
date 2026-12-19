#include "analysis/types/annotate.hpp"

namespace ulsp::analysis::types {
namespace {

std::uint64_t key(extract::Span s) {
    return (std::uint64_t{s.begin} << 32U) | s.end;
}

} // namespace

void annotate(const FileTypes& types, extract::FileFacts& facts) {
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
}

} // namespace ulsp::analysis::types
