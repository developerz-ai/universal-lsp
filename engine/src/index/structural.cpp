// Pattern → tree-sitter query (slice 13 `structural_search`). New beside the
// index queries; uses the analysis parse layer only. A file is parsed once
// for a pattern and its rules, and not at all when a byte search for the
// pattern's literal leaves rules a match out (semgrep's prefilter).
#include "engine/index/structural.hpp"

#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <unordered_map>

namespace ulsp::indexer {
namespace {

using analysis::parse::node_text;

constexpr std::string_view single_prefix = "__ulsp_mv_";
constexpr std::string_view multi_prefix = "__ulsp_multi_";
constexpr std::string_view match_capture = "__match";

bool meta_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

/// `$X` → `__ulsp_mv_X`, `$$$` / `$$$ARGS` → `__ulsp_multi_<n>`.
std::string prepare(std::string_view pattern) {
    std::string out;
    std::size_t multi = 0;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        if (pattern.substr(i, 3) == "$$$") {
            i += 3;
            while (i < pattern.size() && meta_char(pattern[i])) {
                ++i;
            }
            --i;
            out += std::string(multi_prefix) + std::to_string(multi++);
        } else if (pattern[i] == '$' && i + 1 < pattern.size() &&
                   ((pattern[i + 1] >= 'A' && pattern[i + 1] <= 'Z') || pattern[i + 1] == '_')) {
            std::size_t j = i + 1;
            while (j < pattern.size() && meta_char(pattern[j])) {
                ++j;
            }
            out += std::string(single_prefix) + std::string(pattern.substr(i + 1, j - i - 1));
            i = j - 1;
        } else {
            out += pattern[i];
        }
    }
    return out;
}

/// Wrappers that make a statement or expression a whole program in
/// languages whose top level allows neither (Go, C, Java, Rust ...).
constexpr std::array<std::string_view, 6> wrappers{
    "",           "package p\nfunc _() {\n", "void _() {\n", "class _ { void _() {\n",
    "fn _() {\n", "function _() {\n",
};
constexpr std::array<std::string_view, 6> closers{"",        "\n}\n", "\n}\n",
                                                  "\n} }\n", "\n}\n", "\n}\n"};

/// `text` is exactly one placeholder of `prefix` (not merely starting with one).
bool is_placeholder(std::string_view text, std::string_view prefix) {
    return text.starts_with(prefix) && text.size() > prefix.size() &&
           std::all_of(text.begin() + static_cast<std::ptrdiff_t>(prefix.size()), text.end(),
                       [](char c) { return meta_char(c) || (c >= 'a' && c <= 'z'); });
}

std::string escape(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\t') {
            out += "\\t";
        } else if (c == '\r') {
            out += "\\r";
        } else {
            out += c;
        }
    }
    return out;
}

bool punctuation(std::string_view token) {
    constexpr std::string_view skip = "()[]{},;:.\"'`";
    return token.empty() || (token.size() == 1 && skip.find(token[0]) != std::string_view::npos);
}

struct Generator {
    std::string_view text;
    std::map<std::string, int> seen;
    std::vector<std::string> predicates;
    std::vector<std::string> metavariables;
    std::vector<std::string> literals;
    int leaf = 0;

    struct Item {
        std::string query;
        bool named = false;
        bool gap = false;
    };

    std::string node(TSNode n) {
        const std::string_view t = node_text(n, text);
        if (is_placeholder(t, single_prefix)) {
            const std::string name(t.substr(single_prefix.size()));
            const int count = ++seen[name];
            if (count == 1) {
                metavariables.push_back(name);
                return "(_) @" + name;
            }
            const std::string again = name + "__" + std::to_string(count);
            predicates.push_back("(#eq? @" + name + " @" + again + ")");
            return "(_) @" + again;
        }
        const std::uint32_t named = ts_node_named_child_count(n);
        if (named == 0) {
            const std::string cap = "_c" + std::to_string(leaf++);
            predicates.push_back("(#eq? @" + cap + " \"" + escape(t) + "\")");
            literals.emplace_back(t);
            return "(" + std::string(ts_node_type(n)) + ") @" + cap;
        }
        std::vector<Item> items;
        const std::uint32_t count = ts_node_child_count(n);
        for (std::uint32_t i = 0; i < count; ++i) {
            const TSNode child = ts_node_child(n, i);
            const char* field = ts_node_field_name_for_child(n, i);
            const std::string prefix = field != nullptr ? std::string(field) + ": " : "";
            if (!ts_node_is_named(child)) {
                const std::string_view tok = node_text(child, text);
                if (!punctuation(tok)) {
                    items.push_back({prefix + "\"" + escape(tok) + "\"", false, false});
                }
                continue;
            }
            if (std::string_view(ts_node_type(child)) == "comment") {
                continue;
            }
            if (is_placeholder(node_text(child, text), multi_prefix)) {
                items.push_back({"", true, true});
                continue;
            }
            items.push_back({prefix + node(child), true, false});
        }
        std::string out = "(" + std::string(ts_node_type(n));
        for (std::size_t i = 0; i < items.size(); ++i) {
            const bool anchor_before = !items[i].gap && items[i].named &&
                                       (i == 0 ? true : (items[i - 1].named && !items[i - 1].gap));
            if (items[i].gap) {
                continue;
            }
            out += anchor_before ? " . " : " ";
            out += items[i].query;
        }
        if (!items.empty() && items.back().named && !items.back().gap) {
            out += " .";
        }
        return out + ")";
    }
};

} // namespace

struct StructuralPattern::Compiled {
    std::unique_ptr<analysis::parse::CompiledQuery> query;
    std::uint32_t match = analysis::parse::kNoCapture;

    /// The matches under `root`, a tree of `text`, in document order.
    std::vector<Match> collect(TSNode root, std::string_view text, std::size_t limit,
                               const std::stop_token& stop) const {
        std::vector<Match> out;
        std::vector<TSNode> nodes; // of `out`
        analysis::parse::RunOptions options;
        options.stop = stop;
        analysis::parse::run_query(
            *query, root, text, options, [&](const analysis::parse::Match& m) {
                if (out.size() >= limit) {
                    return;
                }
                Match found;
                for (const auto& c : m.captures) {
                    if (c.id == match) {
                        found.start_byte = ts_node_start_byte(c.node);
                        found.end_byte = ts_node_end_byte(c.node);
                        found.start_line = ts_node_start_point(c.node).row;
                        found.end_line = ts_node_end_point(c.node).row;
                        nodes.push_back(c.node);
                        continue;
                    }
                    const std::string_view name = query->capture_name(c.id);
                    if (!name.starts_with('_') && name.find("__") == std::string_view::npos) {
                        found.bindings.push_back(
                            {std::string(name), std::string(node_text(c.node, text))});
                    }
                }
                out.push_back(std::move(found));
            });
        if (nodes.size() == out.size()) { // always: the query captures its match
            set_depths(root, nodes, out, stop);
        }
        return out;
    }

    /// Each match's depth, in one walk of the tree down to the last matched
    /// node — not a climb to the root per match, which is quadratic on deep
    /// nesting.
    static void set_depths(TSNode root, const std::vector<TSNode>& nodes, std::vector<Match>& out,
                           const std::stop_token& stop) {
        std::unordered_multimap<const void*, std::size_t> wanted;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            wanted.emplace(nodes[i].id, i);
        }
        std::size_t left = nodes.size();
        std::size_t visited = 0;
        std::uint32_t depth = 0;
        analysis::parse::TreeCursor cursor(root);
        while (left != 0) {
            constexpr std::size_t every = 4096;
            if (visited++ % every == 0 && stop.stop_requested()) {
                return;
            }
            const TSNode at = ts_tree_cursor_current_node(cursor.get());
            const auto [first, last] = wanted.equal_range(at.id);
            for (auto it = first; it != last; ++it) {
                if (ts_node_eq(nodes[it->second], at)) {
                    out[it->second].depth = depth;
                    --left;
                }
            }
            if (ts_tree_cursor_goto_first_child(cursor.get())) {
                ++depth;
                continue;
            }
            while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
                if (!ts_tree_cursor_goto_parent(cursor.get())) {
                    return;
                }
                --depth;
            }
        }
    }
};

StructuralPattern::StructuralPattern(const analysis::parse::Language& language,
                                     std::string_view pattern)
    : language_(language), compiled_(std::make_unique<Compiled>()) {
    const std::string prepared = prepare(pattern);
    const auto first = prepared.find_first_not_of(" \t\r\n");
    const auto last = prepared.find_last_not_of(" \t\r\n");
    if (first == std::string::npos) {
        throw PatternError("the pattern is empty", "pass code such as `foo($X)`");
    }
    for (std::size_t w = 0; w < wrappers.size(); ++w) {
        const std::string program = std::string(wrappers[w]) + prepared + std::string(closers[w]);
        auto tree = analysis::parse::parse({language.ts_language(), program, nullptr, {}}, {});
        if (!tree) {
            continue;
        }
        const TSNode root = ts_tree_root_node(tree.value().get());
        if (ts_node_has_error(root)) {
            continue;
        }
        const auto begin = static_cast<std::uint32_t>(wrappers[w].size() + first);
        const auto end = static_cast<std::uint32_t>(wrappers[w].size() + last + 1);
        TSNode node = ts_node_descendant_for_byte_range(root, begin, end);
        while (!ts_node_is_named(node) && !ts_node_is_null(ts_node_parent(node))) {
            node = ts_node_parent(node);
        }
        if (ts_node_start_byte(node) != begin || ts_node_end_byte(node) != end) {
            throw PatternError("the pattern `" + std::string(pattern) +
                                   "` is not one syntax node (it covers " +
                                   std::string(ts_node_type(node)) + " partially)",
                               "search for one expression, statement or definition at a time");
        }
        Generator gen{program, {}, {}, {}, {}, 0};
        source_ = gen.node(node) + " @" + std::string(match_capture);
        for (const auto& p : gen.predicates) {
            source_ += "\n" + p;
        }
        source_ = "(" + source_ + ")";
        root_type_ = ts_node_type(node);
        metavariables_ = std::move(gen.metavariables);
        literals_ = std::move(gen.literals);
        std::ranges::sort(literals_, [](const std::string& a, const std::string& b) {
            return std::pair(b.size(), a) < std::pair(a.size(), b); // longest: likeliest absent
        });
        literals_.erase(std::unique(literals_.begin(), literals_.end()), literals_.end());
        try {
            compiled_->query = std::make_unique<analysis::parse::CompiledQuery>(
                language.ts_language(), source_, "structural pattern");
        } catch (const core::ConfigError& e) {
            throw PatternError("the pattern became a query tree-sitter rejects: " + e.problem() +
                                   "\n" + source_,
                               "simplify the pattern; report it if it is valid code");
        }
        compiled_->match = compiled_->query->capture_id(match_capture);
        return;
    }
    throw PatternError("the pattern `" + std::string(pattern) + "` does not parse as " +
                           std::string(language.id()),
                       "write valid " + std::string(language.id()) +
                           " code, with $X for one node and $$$ for any run of nodes");
}

StructuralPattern::~StructuralPattern() = default;

bool StructuralPattern::may_match(std::string_view text) const noexcept {
    return std::ranges::all_of(literals_, [&](const std::string& literal) {
        return text.find(literal) != std::string_view::npos;
    });
}

std::vector<StructuralPattern::Match> StructuralPattern::find(std::string_view text,
                                                              std::size_t limit,
                                                              const std::stop_token& stop) const {
    auto tree = analysis::parse::parse({language_.ts_language(), text, nullptr, {}}, stop);
    if (!tree) {
        return {};
    }
    return compiled_->collect(ts_tree_root_node(tree.value().get()), text, limit, stop);
}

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

std::vector<StructuralPattern::Match> StructuralRules::find(const StructuralPattern& pattern,
                                                            std::string_view text,
                                                            std::size_t limit,
                                                            const std::stop_token& stop) const {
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
    auto matches = pattern.compiled_->collect(root, text, rules_.empty() ? limit : all, stop);
    for (const Rule& rule : rules_) {
        if (matches.empty()) {
            break;
        }
        if (!rule.pattern->may_match(text)) {
            continue; // negated, and it matches nowhere: it holds for every match
        }
        keep_related(matches, rule.pattern->compiled_->collect(root, text, all, stop),
                     rule.within ? Relation::inside : Relation::has, rule.negated, stop);
    }
    if (stop.stop_requested()) {
        return {}; // a query or filter cut short verified nothing
    }
    if (matches.size() > limit) {
        matches.resize(limit);
    }
    return matches;
}

} // namespace ulsp::indexer
