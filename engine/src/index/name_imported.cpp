// Whether an import of the file is what binds a name at a place, and which definition it brings.
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::kNone;
using analysis::extract::RefContext;

std::optional<bool> FileNames::imported(const NameSubject& subject, std::uint32_t begin) {
    const auto rows = binding(subject.name, begin);
    if (rows.empty()) {
        return std::nullopt;
    }
    // `try: from other import run`, `except ImportError: def run()`: it is either.
    const bool defined = !subject.member && !subject.nested && subject.in_file(file_);
    return std::ranges::any_of(rows, [&](std::uint32_t row) {
        return brings(subject, row) ||
               (defined && enclosing(facts_->imports.range[row].bytes.begin) == kNone);
    });
}

std::optional<SiteMeaning> FileNames::meaning(const NameSubject& subject, std::uint32_t begin,
                                              bool certain, ParseBudget& budget) {
    const auto& refs = facts_->refs;
    const auto ref = reference(subject.name, begin);
    if (ref) {
        const bool import = refs.context[*ref] == RefContext::import;
        // `from os import run` in this function: the name is not ours here, whatever
        // the edge says.
        if (const auto told = elixir_meaning(subject, *ref)) {
            return told;
        }
        if (import || refs.receiver[*ref].length == 0) {
            if (!imported(subject, begin).value_or(true)) {
                return SiteMeaning::other;
            }
        }
        if (import || (certain && reach(subject, refs.enclosing[*ref]).ways <= 1)) {
            return SiteMeaning::listed;
        }
        if (const auto type = proven_type(subject, *ref); !type.empty() && subject.member) {
            return last_part(type) == subject.owner ? SiteMeaning::subject
                   : excludes(type, subject)        ? SiteMeaning::other
                                                    : SiteMeaning::open;
        }
    }
    if (!may_ask(begin, budget)) {
        return std::nullopt;
    }
    const auto end = begin + static_cast<std::uint32_t>(subject.name.size());
    const auto place = syntax().at(begin, end);
    // A parameter that a framework fills by its name, or a use of one: `keep(store=store)`.
    if (place.kind == Place::Kind::local &&
        by_provided(subject, place.declared) == NameVerdict::known) {
        return SiteMeaning::subject;
    }
    const auto verdict = by_place(subject, place, begin, end);
    if (verdict == NameVerdict::explained || verdict == NameVerdict::quoted) {
        return SiteMeaning::other;
    }
    return proves(subject, place, begin) ? SiteMeaning::subject : SiteMeaning::open;
}

} // namespace ulsp::indexer
