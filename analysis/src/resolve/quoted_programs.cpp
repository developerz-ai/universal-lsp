#include "quoted_programs.hpp"

#include "lookup.hpp"
#include "python_scopes.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::kNone;

std::uint32_t scope_in(const extract::FileFacts& facts, std::uint32_t def, std::uint32_t program) {
    return program == kNone || def == kNone ||
                   facts.quoted_at(facts.defs.name_range[def].bytes.begin) == program
               ? def
               : kNone;
}

std::uint32_t scope_of(const extract::FileFacts& facts, std::uint32_t ref) {
    const auto at = facts.refs.range[ref].bytes.begin;
    const auto def = scope_in(facts, facts.refs.enclosing[ref], facts.quoted_at(at));
    const bool head =
        facts.language == "python" && def != kNone &&
        (extract::callable(facts.defs.kind[def]) || extract::names_type(facts.defs.kind[def])) &&
        at < facts.defs.signature[def].end;
    return head ? python_head_scope(facts.defs, def) : def;
}

bool QuotedPrograms::closed(std::uint32_t ref) const {
    const auto& languages = in_.ws_.languages;
    const auto at = in_.facts_.refs.range[ref].bytes.begin;
    return in_.facts_.quoted_at(at) != kNone &&
           (c_family(in_.self_.language) ||
            languages.family(in_.facts_.language_at(at)) != languages.family(in_.self_.language));
}

Outcome QuotedPrograms::inside(std::uint32_t ref) {
    const auto& refs = in_.facts_.refs;
    if (refs.receiver[ref].length != 0) {
        return Outcome::park(); // the rules of its language are not this file's
    }
    in_.at_ = refs.range[ref].bytes.begin;
    return in_.local(in_.consult(in_.facts_.str(refs.name[ref])), refs.context[ref],
                     scope_of(in_.facts_, ref));
}

void QuotedPrograms::hide(std::uint32_t ref, Outcome& o) const {
    const auto& own = in_.facts_;
    const auto program = own.quoted_at(own.refs.range[ref].bytes.begin);
    if (program == kNone || o.targets.empty()) {
        return;
    }
    const auto hides = [&](Sid name) {
        return std::ranges::any_of(in_.self_.quoted->find(name), [&](std::uint32_t d) {
            const auto kind = own.defs.kind[d];
            return (extract::names_type(kind) || kind == extract::DefKind::module) &&
                   own.quoted_at(own.defs.name_range[d].bytes.begin) == program;
        });
    };
    const auto hidden = [&](SymRef target) {
        const auto& there = in_.rec(target.file);
        if (target.file == in_.file_ && there.is_quoted(target.def)) {
            return false;
        }
        for (auto d = target.def; d != kNone; d = there.surface().defs.parent[d]) {
            const auto kind = there.surface().defs.kind[d];
            if ((extract::names_type(kind) || kind == extract::DefKind::module) &&
                hides(there.def_name[d])) {
                return true;
            }
        }
        return false;
    };
    if (std::erase_if(o.targets, hidden) != 0) {
        // What is left was no more certain for the company it was in.
        auto left = Outcome::of(std::move(o.targets), graph::Provenance::heuristic);
        left.demote();
        o = left.found() ? std::move(left) : Outcome::park();
    }
}

} // namespace ulsp::analysis::resolve
