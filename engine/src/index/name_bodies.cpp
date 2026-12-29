// What a framework makes of a place: the type whose members a test's body has with nothing in
// front of them, and the function whose result a parameter is given.
#include "analysis/extract/type_hints.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::kNone;
using analysis::extract::names_type;

std::vector<std::string_view> FileNames::types_around(std::uint32_t offset) const {
    std::vector<std::string_view> out;
    const auto& defs = facts_->defs;
    for (auto d = enclosing(offset); d != kNone; d = defs.parent[d]) {
        if (names_type(defs.kind[d])) {
            out.push_back(facts_->str(defs.name[d]));
        } else if (defs.kind[d] == DefKind::method && defs.parent[d] == kNone) {
            out.push_back(owner_part(facts_->str(defs.qualified_name[d])));
        } else if (language_->id() == "cpp" && !facts_->receiver_of(d).empty()) {
            out.push_back(last_part(facts_->receiver_of(d))); // the fixture of a test
        }
    }
    return out;
}

bool FileNames::in_a_macros_body(std::uint32_t offset, bool told) const {
    if (language_->id() != "cpp") {
        return false;
    }
    const auto& defs = facts_->defs;
    for (auto d = enclosing(offset); d != kNone; d = defs.parent[d]) {
        const auto name = defs.name_range[d].bytes;
        const bool test = std::ranges::binary_search(titles_, d);
        if (defs.kind[d] == DefKind::function && offset >= name.end &&
            (test ? told : defs.range[d].bytes.begin == name.begin)) {
            return true;
        }
    }
    return false;
}

std::optional<NameVerdict> FileNames::by_provided(const NameSubject& subject, std::uint32_t begin) {
    const auto ref = reference(subject.name, begin);
    const auto& refs = facts_->refs;
    if (!ref || !facts_->str(refs.receiver[*ref]).starts_with(analysis::extract::kProvided)) {
        return std::nullopt;
    }
    const Reach& scope = reach(subject, refs.enclosing[*ref]);
    return scope.subject                            ? NameVerdict::known
           : scope.others != 0 || !subject.provider ? NameVerdict::explained
                                                    : NameVerdict::open;
}

} // namespace ulsp::indexer
