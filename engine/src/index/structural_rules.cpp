// The inside / has / not rules of a structural search: a pattern's matches
// filtered by other patterns' matches on the same tree. One parse per file
// for all of them, none when a byte search rules a match out; containment by
// an index over the rule's matches; binding text copied only for the matches
// returned.
#include "analysis/parse/parser_pool.hpp"
#include "engine/index/structural.hpp"
#include "index/structural_compiled.hpp"

#include <algorithm>
#include <limits>
#include <span>

namespace ulsp::indexer {
namespace {

/// A rule's matches, indexed for "does one enclose / lie within this node" in
/// O(log n). In one tree a span that contains another belongs to an ancestor,
/// and nodes with equal spans are nested: depth tells which is the ancestor.
class Spans {
public:
    explicit Spans(const std::vector<StructuralPattern::Match>& matches) {
        spans_.reserve(matches.size());
        for (const auto& m : matches) {
            spans_.push_back({m.start_byte, m.end_byte, m.depth});
        }
        std::ranges::sort(spans_);
        widest_before_.assign(spans_.size() + 1, 0);
        for (std::size_t i = 0; i < spans_.size(); ++i) {
            widest_before_[i + 1] = std::max(widest_before_[i], spans_[i].end);
        }
        narrowest_from_.assign(spans_.size() + 1, std::numeric_limits<std::uint32_t>::max());
        for (std::size_t i = spans_.size(); i-- > 0;) {
            narrowest_from_[i] = std::min(narrowest_from_[i + 1], spans_[i].end);
        }
    }

    /// A strict ancestor of `m` is among the matches.
    bool encloses(const StructuralPattern::Match& m) const {
        const auto [first, last] = same_start(m);
        return widest_before_[first] >= m.end_byte ||                  // starts earlier
               (first != last && spans_[last - 1].end > m.end_byte) || // ends later
               std::ranges::any_of(same_span(m), [&](const Span& s) { return s.depth < m.depth; });
    }

    /// A strict descendant of `m` is among the matches.
    bool within(const StructuralPattern::Match& m) const {
        const auto [first, last] = same_start(m);
        return narrowest_from_[last] <= m.end_byte ||               // starts later
               (first != last && spans_[first].end < m.end_byte) || // ends earlier
               std::ranges::any_of(same_span(m), [&](const Span& s) { return s.depth > m.depth; });
    }

private:
    struct Span {
        std::uint32_t start = 0;
        std::uint32_t end = 0;
        std::uint32_t depth = 0;

        friend auto operator<=>(const Span&, const Span&) = default;
    };

    std::pair<std::size_t, std::size_t> same_start(const StructuralPattern::Match& m) const {
        const auto range = std::ranges::equal_range(spans_, m.start_byte, {}, &Span::start);
        return {static_cast<std::size_t>(range.begin() - spans_.begin()),
                static_cast<std::size_t>(range.end() - spans_.begin())};
    }

    /// The matches spanning exactly `m`'s bytes: `m` itself and nodes nested
    /// with it, a handful at most.
    std::span<const Span> same_span(const StructuralPattern::Match& m) const {
        const auto range =
            std::ranges::equal_range(spans_, std::pair(m.start_byte, m.end_byte), {},
                                     [](const Span& s) { return std::pair(s.start, s.end); });
        return {range.begin(), range.end()};
    }

    std::vector<Span> spans_;
    std::vector<std::uint32_t> widest_before_;  // max end of spans_[0, i)
    std::vector<std::uint32_t> narrowest_from_; // min end of spans_[i, n)
};

} // namespace

void keep_related(std::vector<StructuralPattern::Match>& matches,
                  const std::vector<StructuralPattern::Match>& others, Relation relation,
                  bool negated, const std::stop_token& stop) {
    const Spans index(others);
    std::size_t polled = 0;
    std::erase_if(matches, [&](const StructuralPattern::Match& m) {
        constexpr std::size_t every = 4096;
        if (polled++ % every == 0 && stop.stop_requested()) {
            return true;
        }
        const bool holds = relation == Relation::inside ? index.encloses(m) : index.within(m);
        return holds == negated;
    });
    if (stop.stop_requested()) {
        matches.clear(); // cut short: nothing was verified
    }
}

StructuralRules::StructuralRules(const analysis::parse::Language& language,
                                 const StructuralRuleSpec& spec) {
    const auto add = [&](std::string_view name, const std::string& pattern, bool within,
                         bool negated) {
        if (pattern.empty()) {
            return;
        }
        try {
            rules_.push_back(
                {std::make_unique<StructuralPattern>(language, pattern), within, negated});
        } catch (const PatternError& e) {
            throw PatternError("rule `" + std::string(name) + "`: " + e.problem(), e.fix());
        }
        description_ +=
            (description_.empty() ? "" : "; ") + std::string(name) + " `" + pattern + "`";
    };
    add("inside", spec.inside, true, false);
    add("has", spec.has, false, false);
    add("not inside", spec.not_inside, true, true);
    add("not has", spec.not_has, false, true);
}

std::vector<StructuralPattern::Match>
StructuralRules::find(const StructuralPattern& pattern, std::string_view text, std::size_t limit,
                      const std::stop_token& stop, std::size_t* copied) const {
    using Bindings = StructuralPattern::Compiled::Bindings;
    if (copied != nullptr) {
        *copied = 0;
    }
    // A rule that must match somewhere and cannot: nothing is kept.
    if (!pattern.may_match(text) || std::ranges::any_of(rules_, [&](const Rule& rule) {
            return !rule.negated && !rule.pattern->may_match(text);
        })) {
        return {};
    }
    auto tree = analysis::parse::parse({pattern.language_.ts_language(), text, nullptr, {}}, stop);
    if (!tree) {
        return {};
    }
    const TSNode root = ts_tree_root_node(tree.value().get());
    constexpr auto all = std::numeric_limits<std::size_t>::max();
    // Ranges only until the limit has cut the list: candidates nest, and so
    // does the text they bind.
    auto matches = pattern.compiled_->collect(root, text, rules_.empty() ? limit : all, stop,
                                              Bindings::ranges);
    for (const Rule& rule : rules_) {
        if (matches.empty()) {
            break;
        }
        if (!rule.pattern->may_match(text)) {
            continue; // negated, and it matches nowhere: it holds for every match
        }
        keep_related(matches,
                     rule.pattern->compiled_->collect(root, text, all, stop, Bindings::none),
                     rule.within ? Relation::inside : Relation::has, rule.negated, stop);
    }
    if (stop.stop_requested()) {
        return {}; // a query or filter cut short verified nothing
    }
    if (matches.size() > limit) {
        matches.resize(limit);
    }
    const std::size_t bytes = StructuralPattern::Compiled::copy_text(matches, text);
    if (copied != nullptr) {
        *copied = bytes;
    }
    return matches;
}

} // namespace ulsp::indexer
