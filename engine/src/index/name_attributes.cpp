// Ruby's `def total=(v)` is called by a name that no text spells: `till.total = 1`,
// `till.update(total: 1)`, `permit(:total)`. Where `total` stands for it.
#include "analysis/extract/code_words.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <set>

namespace ulsp::indexer {

using analysis::extract::RefContext;

namespace {

/// Whether what follows `end` is assigned to: `= 1`, `+= 1`, `<<= 1`; no `==`, `=~`, `=>` or `<=`.
bool is_assigned(std::string_view text, std::size_t end) {
    const auto from = std::min(text.find_first_not_of(" \t", end), text.size());
    const auto at = std::min(text.find_first_not_of("+-*/%|&^<>", from), text.size());
    const auto before = text.substr(from, at - from);
    const auto after = text.substr(at, 2);
    return after.starts_with('=') && after != "==" && after != "=~" && after != "=>" &&
           before != "<" && before != ">";
}

} // namespace

bool FileNames::is_attribute(const NameSubject& subject, std::uint32_t begin) {
    // `x.total=1`: the receiver tells it from `:total=`, which is the whole name.
    return !subject.attribute.empty() && (!text_.substr(begin).starts_with(subject.name) ||
                                          references(subject.attribute).at.contains(begin));
}

std::optional<NameVerdict> FileNames::attribute_by_facts(const NameSubject& subject,
                                                         std::uint32_t begin) {
    if (by_definition(subject, begin)) {
        return NameVerdict::explained; // `attr_writer :total`, `def total=(v)`, a parameter
    }
    const auto& spelled = references(subject.attribute);
    const auto at = spelled.at.find(begin);
    if (at == spelled.at.end()) {
        return std::nullopt;
    }
    const auto ref = at->second;
    const auto& refs = facts_->refs;
    const auto end = begin + static_cast<std::uint32_t>(subject.attribute.size());
    if (refs.receiver[ref].length == 0) {
        return refs.context[ref] == RefContext::constant ? std::nullopt // a key of a hash
                                                         : std::optional(NameVerdict::explained);
    }
    if (!is_assigned(text_, end)) {
        return NameVerdict::explained; // `till.total` reads it
    }
    const auto scope = refs.enclosing[ref];
    const Reach there = reach_of(subject, ref);
    if (there.listed) {
        return NameVerdict::known;
    }
    std::set<WrittenWay> ways;
    if (const auto in = spelled.in.find(scope); in != spelled.in.end()) {
        for (const auto each : in->second) {
            ways.insert(written_way(*facts_, each, there.guessed || subject.crowded));
        }
    }
    if ((there.others != 0 && (there.single || there.others >= ways.size())) ||
        by_type(proven_type(subject, ref), subject) != ByType::open) {
        return NameVerdict::explained;
    }
    return NameVerdict::open;
}

NameVerdict FileNames::attribute_by_syntax(std::uint32_t begin, std::uint32_t end) {
    const auto before = begin > 0 ? text_[begin - 1] : '\0';
    const auto place = syntax().at(begin, end);
    const bool symbol = before == ':' && (begin < 2 || text_[begin - 2] != ':');
    switch (place.kind) {
    case Place::Kind::key: // `update(total: 1)`; `@total` is the object's own
        return before == '@' ? NameVerdict::explained : NameVerdict::open;
    case Place::Kind::quoted:
        return NameVerdict::quoted;
    case Place::Kind::plain: // `permit(:total)`, `%i[total]`
        return symbol || syntax().node(begin, end).type == "string_content"
                   ? NameVerdict::quoted
                   : NameVerdict::explained;
    default:
        return NameVerdict::explained;
    }
}

} // namespace ulsp::indexer
