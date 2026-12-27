// A method that a framework runs where other names are called (plugin.lua `runs`):
// `SyncJob.perform_later(1)` of `perform`. The word is another one, so a search for the method's
// name finds no such call, and each of them is a reference to it all the same (extract::kRun).
#include "analysis/extract/type_hints.hpp"
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>

namespace ulsp::indexer {

std::vector<std::string_view> run_words(const IndexSnapshot& snap, const NameSubject& subject) {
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

NameVerdict FileNames::by_run(const NameSubject& subject, std::uint32_t begin) {
    const auto ref = reference(subject.name, begin);
    if (!ref || !facts_->str(facts_->refs.receiver[*ref]).starts_with(analysis::extract::kRun)) {
        return NameVerdict::explained; // `receive(:perform_later)`, a comment, a method's name
    }
    const Reach& scope = reach(subject, facts_->refs.enclosing[*ref]);
    if (scope.subject) {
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

bool FileNames::unspelled(std::uint32_t ref) const {
    return facts_->str(facts_->refs.receiver[ref]).starts_with(analysis::extract::kRun);
}

} // namespace ulsp::indexer
