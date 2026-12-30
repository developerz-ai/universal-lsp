// What the index proves of a place whoever asks: which definition stands there, or which ones a
// certain edge gives it (index/asked_name.hpp).
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/added_definitions.hpp"
#include "index/name_verdict.hpp"
#include "index/single_refs.hpp"

#include <algorithm>
#include <set>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::RefContext;
using analysis::extract::Span;
using analysis::index::Row;

std::vector<std::uint32_t> FileNames::named_at(std::uint32_t offset) {
    if (!names_) {
        const auto& defs = facts_->defs;
        names_.emplace(defs.size(), [&](std::uint32_t d) {
            const auto name = defs.name_range[d].bytes;
            const bool text =
                std::ranges::binary_search(titles_, d) && !name_byte(text_[name.begin]);
            return text ? Span{} : name; // `it("shuts", ...)` spells it
        });
    }
    return names_->at(offset);
}

std::vector<std::uint32_t> FileNames::heads_at(std::uint32_t offset) {
    if (!heads_) {
        const auto& defs = facts_->defs;
        heads_.emplace(defs.size(), [&](std::uint32_t d) {
            return analysis::extract::callable(defs.kind[d])
                       ? Span{defs.range[d].bytes.begin, defs.name_range[d].bytes.end}
                       : Span{};
        });
    }
    return heads_->at(offset);
}

std::vector<std::uint32_t> FileNames::parameters_at(std::uint32_t offset) {
    if (!parameters_) {
        parameters_.emplace(facts_->params.size(),
                            [&](std::uint32_t p) { return facts_->params.span[p]; });
    }
    return parameters_->at(offset);
}

std::size_t FileNames::ways(const std::string& name, std::uint32_t scope, bool apart) {
    std::set<WrittenWay> found;
    const auto& refs = facts_->refs;
    const auto& in = references(name).in;
    const auto here = in.find(scope);
    for (const auto i : here == in.end() ? std::vector<std::uint32_t>{} : here->second) {
        if (refs.keyword_owner(i) == nullptr && refs.context[i] != RefContext::import) {
            found.insert(written_way(*facts_, i, apart));
        }
    }
    return found.size();
}

void FileNames::add_edge(Reach& out, std::set<std::string_view>& others, const NameSubject& subject,
                         Row to, bool sure) const {
    const auto& t = snap_.symbols();
    const bool ours = subject.has_node(snap_.row_node(to));
    const Row own = snap_.graph().ref(subject.nodes.front()).row;
    const auto part = ours               ? std::nullopt
                      : subject.part(to) ? subject.part(to)
                                         : setter_of(snap_, own, to);
    out.unsure = out.unsure || !sure;
    out.proven += sure && (part || ours) && out.proven == 0 ? 1U : 0U;
    if (ours) {
        out.subject = true;
    } else if (part) {
        (*part ? out.along : out.again) |= sure;
    } else if (subject.type && sure && subject.has_node(snap_.row_node(name_owner(snap_, to)))) {
        out.along = true;
    } else if (same_template(t.qualified_name(to), subject)) {
        return; // `Ref<T&>` and `Ref`: the edge does not tell a template's cases apart
    } else if (sure && !told_by_labels(snap_, own, to)) {
        others.insert(t.qualified_name(to));
    } else {
        out.guessed = true;
    }
}

bool FileNames::or_a_member(const NameSubject& subject, std::uint32_t ref) const {
    const auto node = node_of(facts_->refs.enclosing[ref]);
    if (language_->id() != "kotlin" || subject.member || node == kNoIndex ||
        facts_->refs.receiver[ref].length != 0) {
        return false;
    }
    const auto& t = snap_.symbols();
    return std::ranges::any_of(snap_.graph().out(node), [&](const QueryEdge& e) {
        const Row to = snap_.graph().ref(e.node).row;
        return to != kNoIndex && is_dependency(e.kind) && !certain(e) &&
               t.name(to) == subject.name && !owner_of(t, to).empty() && t.parent[to] != kNoIndex;
    });
}

const FileNames::Reach& FileNames::reach(const NameSubject& subject, std::uint32_t scope) {
    const auto [it, fresh] = reach_.try_emplace({&subject, scope});
    Reach& out = it->second;
    if (!fresh) {
        return out;
    }
    std::set<std::string_view> others;
    if (const auto node = node_of(scope); node != kNoIndex) {
        for (const QueryEdge& e : snap_.graph().out(node)) {
            const Row to = snap_.graph().ref(e.node).row;
            if (to != kNoIndex && is_dependency(e.kind) &&
                (snap_.symbols().name(to) == subject.name ||
                 setter(snap_.symbols().name(to), subject.name))) {
                add_edge(out, others, subject, to, certain(e));
            }
        }
    }
    out.listed = out.subject;
    out.others = others.size();
    out.proven += out.others;
    out.ways = ways(subject.name, scope, out.guessed || subject.crowded);
    return out;
}

FileNames::Reach FileNames::reach_of(const NameSubject& subject, std::uint32_t ref) {
    const Reach& scope = reach(subject, facts_->refs.enclosing[ref]);
    const auto alone = proven_alone(ref);
    if (!alone) {
        return scope;
    }
    Reach out;
    std::set<std::string_view> others;
    for (const Row to : *alone) {
        add_edge(out, others, subject, to, true);
    }
    // By the rule of the list itself: that leaves out what is proven to be another's.
    const SingleRefs single(snap_, subject.nodes.front(),
                            [&](std::uint32_t node) { return subject.has_node(node); });
    out.listed = scope.listed && single.of(file_, ref) != RefMeaning::another;
    out.others = others.size();
    out.proven += out.others;
    out.ways = 1;
    out.single = true;
    return out;
}

std::optional<std::vector<Row>> FileNames::proven_alone(std::uint32_t ref) const {
    if (!as_indexed()) {
        return std::nullopt;
    }
    const auto kept = proven_ref(snap_, file_, ref);
    if (kept.empty()) {
        return std::nullopt;
    }
    std::vector<Row> rows;
    for (const ProvenRef& each : kept) {
        const auto node = snap_.graph().dense(each.node);
        if (const Row row = node ? snap_.graph().ref(*node).row : kNoIndex; row != kNoIndex) {
            rows.push_back(row);
        }
    }
    return rows;
}

const std::vector<Row>& FileNames::meant(const AskedName& name, std::uint32_t scope) {
    const auto [it, fresh] = meant_.try_emplace({&name, scope});
    const auto node = fresh ? node_of(scope) : kNoIndex;
    if (node == kNoIndex) {
        return it->second;
    }
    const auto& t = snap_.symbols();
    std::vector<Row> rows;
    std::set<std::string_view> symbols;
    for (const QueryEdge& e : snap_.graph().out(node)) {
        const Row to = snap_.graph().ref(e.node).row;
        if (to == kNoIndex || !is_dependency(e.kind) || t.name(to) != name.text()) {
            continue;
        }
        if (!certain(e)) {
            return it->second;
        }
        rows.push_back(to);
        symbols.insert(t.qualified_name(to));
    }
    if (symbols.size() >= ways(std::string(name.text()), scope, name.crowded())) {
        it->second = std::move(rows);
    }
    return it->second;
}

std::optional<ProvenPlace> FileNames::proven(const AskedName& name, std::uint32_t begin) {
    const auto& defs = facts_->defs;
    if (const auto named = named_at(begin); !named.empty()) {
        const auto d = named.front();
        // `const { run } = till` may read a member (may_take_a_member).
        const bool value = defs.kind[d] == DefKind::constant || defs.kind[d] == DefKind::variable;
        const auto heads = heads_at(begin);
        if (rows_[d] == kNoIndex || facts_->str(defs.name[d]) != name.text() ||
            (value && speech(language_->id()) == speech("javascript")) ||
            std::ranges::any_of(heads, [&](std::uint32_t head) { return head != d; }) ||
            of_any_type(snap_, snap_.row_node(rows_[d])) || adds_to_another(*facts_, d) ||
            handed_on(d, name.text(), begin)) {
            return std::nullopt;
        }
        return ProvenPlace{{rows_[d]}, true};
    }
    const auto ref = reference(std::string(name.text()), begin);
    if (!ref || facts_->refs.keyword_owner(*ref) != nullptr ||
        facts_->refs.context[*ref] == RefContext::import || !heads_at(begin).empty() ||
        !parameters_at(begin).empty() || read_early(*ref)) {
        return std::nullopt;
    }
    const auto alone = proven_alone(*ref);
    const auto& rows = alone ? *alone : meant(name, facts_->refs.enclosing[*ref]);
    return rows.empty() ? std::nullopt : std::optional(ProvenPlace{rows, false});
}

} // namespace ulsp::indexer
