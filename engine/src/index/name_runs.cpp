// A method that a framework runs where other names are called (plugin.lua `runs`):
// `SyncJob.perform_later(1)` of `perform`. The word is another one, so a search for the method's
// name finds no such call, and each of them is a reference to it all the same (extract::kRun).
#include "analysis/extract/type_hints.hpp"
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>

namespace ulsp::indexer {

std::vector<std::string_view> run_words(const IndexSnapshot& snap, const NameSubject& subject) {
    if (const auto part = module_part(snap, snap.graph().ref(subject.nodes.front()).row);
        !part.empty()) {
        return {part};
    }
    std::vector<std::string_view> out;
    const auto* language = subject.member ? snap.languages().find(subject.language) : nullptr;
    if (language == nullptr) {
        return out;
    }
    for (const auto& rule : language->rules().runs) {
        if (rule.method == subject.name) {
            out.insert(out.end(), rule.calls.begin(), rule.calls.end());
            out.insert(out.end(), rule.given.begin(), rule.given.end());
        }
    }
    return out;
}

std::optional<NameVerdict> FileNames::by_run(const NameSubject& subject, std::uint32_t begin,
                                             ParseBudget& budget) {
    if (!subject.member) { // its module_part()
        const auto verdict = by_module_path(subject, begin);
        if (verdict != NameVerdict::open) {
            return verdict;
        }
        if (!may_ask(begin, budget)) {
            return std::nullopt;
        }
        const auto size = static_cast<std::uint32_t>(last_part(subject.name).size());
        const auto kind = syntax().at(begin, begin + size).kind;
        const bool code = kind != Place::Kind::text && kind != Place::Kind::quoted;
        return code ? NameVerdict::open : NameVerdict::explained;
    }
    const auto ref = reference(subject.name, begin);
    if (!ref || !facts_->str(facts_->refs.receiver[*ref]).starts_with(analysis::extract::kRun)) {
        return NameVerdict::explained; // `receive(:perform_later)`, a comment, a method's name
    }
    const Reach scope = reach_of(subject, *ref);
    if (scope.listed) {
        return NameVerdict::known;
    }
    if (scope.others != 0 && scope.others >= scope.ways) {
        return NameVerdict::explained;
    }
    const auto type = last_part(receiver_type(*ref));
    if (type.empty() || related(type, subject)) {
        return NameVerdict::open;
    }
    // `Alias = SyncJob`: what a constant holds is not read.
    const auto& t = snap_.symbols();
    const bool held = std::ranges::any_of(snap_.exact(type), [&](Row row) {
        return t.name(row) == type && speech(t.language(row)) == speech(subject.language) &&
               !analysis::graph::names_type(t.kind[row]);
    });
    return held ? NameVerdict::open : NameVerdict::explained;
}

std::optional<std::uint32_t> FileNames::handed_on(std::uint32_t def, std::string_view name,
                                                  std::uint32_t begin) {
    if (language_->id() != "ruby") {
        return std::nullopt;
    }
    if (!handed_on_) {
        handed_on_.emplace();
        const auto& refs = facts_->refs;
        for (std::uint32_t r = 0; r < refs.size(); ++r) {
            if (hands_on(*facts_, r)) {
                handed_on_->try_emplace(refs.range[r].bytes.begin, r);
            }
        }
    }
    const auto found = handed_on_->find(begin);
    return found != handed_on_->end() && facts_->refs.enclosing[found->second] == def &&
                   facts_->str(facts_->refs.name[found->second]) == name
               ? std::optional(found->second)
               : std::nullopt;
}

bool FileNames::unspelled(std::uint32_t ref) const {
    const auto& refs = facts_->refs;
    if (facts_->str(refs.receiver[ref]).starts_with(analysis::extract::kRun)) {
        return true;
    }
    // A symbol in front of the name of the method around it, or that name: `:total`.
    const auto def = refs.enclosing[ref];
    const auto at = refs.range[ref].bytes.begin;
    return language_->id() == "ruby" && def != analysis::extract::kNone && at != 0 &&
           text_[at - 1] == ':' && at <= facts_->defs.name_range[def].bytes.begin;
}

} // namespace ulsp::indexer
