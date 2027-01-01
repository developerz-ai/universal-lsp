// Compiles a tree-sitter query once and runs it with the predicates and
// directives tags.scm / locals.scm / injections.scm / plugin queries rely on.
// tree-sitter itself evaluates none of them; a query whose predicate this file
// does not know is rejected at compile time (ConfigError), never ignored —
// an ignored `#not-match?` silently turns into extra matches.
//
// Supported: #eq? #not-eq? #any-eq? #match? #not-match? #any-of? #not-any-of?
// #is? / #is-not? local · #strip! · #select-adjacent! · #set-adjacent! · #set!
//
// A pattern that opens with a repeated sibling, `((comment)* @doc . NODE)`, is
// compiled without it and its run read off the tree (parse/leading_runs.hpp).
//
// Bounded: every run sets a match limit. When tree-sitter drops in-progress
// matches to stay under it, the run reports `exceeded_match_limit` and the
// caller flags its result partial. Cancellation is checked by tree-sitter's
// query progress callback and between matches.
#ifndef ULSP_ANALYSIS_PARSE_QUERY_RUNNER_HPP
#define ULSP_ANALYSIS_PARSE_QUERY_RUNNER_HPP

#include "analysis/parse/text_regex.hpp"
#include "analysis/parse/ts_handles.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ulsp::analysis::parse {

class LocalsIndex;
struct LeadingRun;

inline constexpr std::uint32_t kNoCapture = std::numeric_limits<std::uint32_t>::max();

/// Heterogeneous hash: a string set looked up by string_view, no allocation
/// per predicate check.
struct TextHash {
    using is_transparent = void;

    std::size_t operator()(std::string_view s) const noexcept {
        return std::hash<std::string_view>{}(s);
    }
};

using TextSet = std::unordered_set<std::string, TextHash, std::equal_to<>>;

enum class PredicateOp : std::uint8_t {
    eq,
    not_eq_,
    match,
    not_match,
    any_of,
    not_any_of,
    is_local,
    is_not_local,
    select_adjacent,
    strip,
    /// Neovim's #has-ancestor? / #not-has-ancestor?: `literals` are node types.
    has_ancestor,
    not_has_ancestor,
    has_parent,
    not_has_parent,
    /// #has-field? @c f g: the node has a child in a field in `literals`.
    has_field,
    /// #has-ancestor-through? @c through a b: past the ancestors of type
    /// `through` that close as @c does (their last child's first token), the
    /// first other is of a type in `literals`.
    has_ancestor_through,
};

struct Predicate {
    PredicateOp op = PredicateOp::eq;
    std::uint32_t capture = kNoCapture;
    /// #eq? against another capture; #select-adjacent!'s anchor capture.
    std::uint32_t other_capture = kNoCapture;
    /// #eq? literal, or the literal alternatives of a `^(a|b)$` regex / #any-of?.
    TextSet literals;
    /// The literals are in lower case and stand for every case: `^([oO][nN]|1)$`.
    bool any_case = false;
    /// #has-ancestor-through?'s node type to pass.
    std::string through;
    std::optional<TextRegex> regex;
};

/// Bytes left out of a node at its two ends: `realm` is all but the first of `:realm`, and
/// `age` all but the last two of Elixir's `age: `, which its grammar has as one token.
struct Cut {
    std::uint32_t front = 0;
    std::uint32_t back = 0;
};

struct Property {
    std::string key;
    std::string value;
};

/// A Lua pattern (Neovim's #lua-match?) as the ECMAScript regex that matches
/// the same strings. Throws ConfigError for %b, %f and back-references.
std::string lua_pattern_to_regex(std::string_view pattern);

class CompiledQuery {
public:
    /// Throws ConfigError naming `what` (e.g. "tsx tags.scm"), the byte offset
    /// and the error kind when the source does not compile, or when it uses a
    /// predicate this runner does not implement.
    CompiledQuery(const TSLanguage* language, std::string_view source, std::string what);

    const TSQuery* get() const noexcept { return query_.get(); }

    const std::string& what() const noexcept { return what_; }

    std::uint32_t capture_count() const noexcept {
        return static_cast<std::uint32_t>(capture_names_.size());
    }

    std::string_view capture_name(std::uint32_t id) const { return capture_names_.at(id); }

    std::uint32_t pattern_count() const noexcept {
        return static_cast<std::uint32_t>(patterns_.size());
    }

    /// The capture's id, or kNoCapture when the query has no such capture.
    std::uint32_t capture_id(std::string_view name) const noexcept;

    std::span<const Predicate> predicates(std::uint32_t pattern) const {
        return patterns_.at(pattern).predicates;
    }

    /// Some pattern has `#is? local` / `#is-not? local` or captures
    /// `@reference.local`: running it needs a LocalsIndex.
    bool uses_locals() const noexcept;

    /// Turns off the patterns that capture nothing but `names` (and helpers, `@_x`): a
    /// run no longer pays for them. Before the query is shared.
    void disable_patterns_of(std::span<const std::string_view> names);

    /// The first pattern that starts at or after `offset` in the query's text.
    std::uint32_t first_pattern_from(std::size_t offset) const;

    /// A `#set!` property of `pattern` (empty for a key-only `#set!`), or
    /// nullopt when the pattern sets none by `key`.
    std::optional<std::string_view> property(std::uint32_t pattern, std::string_view key) const;

    /// `text` with the pattern's `#strip!` regex for `capture` removed
    /// (every occurrence); `text` unchanged when the pattern strips nothing.
    std::string strip(std::uint32_t pattern, std::uint32_t capture, std::string_view text) const;

    /// What `#strip!` takes off the ends of `text`, a node's: a regex that matches at the
    /// front (`"^:"`) or up to the end (`":\\s*$"`). What is left has a place in the source.
    Cut cut(std::uint32_t pattern, std::uint32_t capture, std::string_view text) const;

    /// A pattern's leading run, lifted out of what tree-sitter runs: `capture`
    /// (kNoCapture when it has none) is on the node the run stands before.
    struct Lead {
        std::uint32_t capture = kNoCapture;
        std::string type;
    };

    const Lead& lead(std::uint32_t pattern) const { return patterns_.at(pattern).lead; }

private:
    struct Pattern {
        std::vector<Predicate> predicates;
        std::vector<Property> properties;
        Lead lead;
    };

    void read_predicates(std::uint32_t pattern, const TSLanguage* language);
    void read_leads(std::span<const LeadingRun> runs);

    std::string what_;
    QueryHandle query_;
    std::vector<std::string> capture_names_;
    std::vector<Pattern> patterns_;
};

struct Capture {
    std::uint32_t id = kNoCapture;
    TSNode node{};
};

struct Match {
    std::uint32_t pattern = 0;
    std::span<const Capture> captures;
};

/// Generous enough that no fixture or ordinary file reaches it; pathological
/// input (a match in progress from each of thousands of siblings) does, and is flagged.
inline constexpr std::uint32_t kDefaultMatchLimit = 2048;

struct RunOptions {
    std::uint32_t match_limit = kDefaultMatchLimit;
    std::stop_token stop;
    /// Backs `#is? local` / `#is-not? local`; without it both predicates treat
    /// every node as non-local.
    const LocalsIndex* locals = nullptr;
    /// Only matches of nodes that overlap bytes [from, to), each whole.
    std::uint32_t from = 0;
    std::uint32_t to = std::numeric_limits<std::uint32_t>::max();
    /// No pattern starts deeper than this below `root` (0: at `root` only), and
    /// the cursor does not walk where none can match.
    std::uint32_t max_start_depth = std::numeric_limits<std::uint32_t>::max();
};

struct RunResult {
    bool exceeded_match_limit = false;
    bool cancelled = false;
};

using MatchFn = void (*)(const void* context, const Match& match);

/// Runs `query` over `root` on the thread's query cursor. `source` is the text
/// the tree was parsed from (host text for injected trees). Not re-entrant on
/// one thread: running a query from inside a match callback is an InvariantError.
RunResult run_query(const CompiledQuery& query, TSNode root, std::string_view source,
                    const RunOptions& options, MatchFn on_match, const void* context);

template <class F>
RunResult run_query(const CompiledQuery& query, TSNode root, std::string_view source,
                    const RunOptions& options, const F& on_match) {
    return run_query(
        query, root, source, options,
        [](const void* context, const Match& match) { (*static_cast<const F*>(context))(match); },
        static_cast<const void*>(&on_match));
}

/// The text a node spans in `source`.
inline std::string_view node_text(TSNode node, std::string_view source) {
    if (ts_node_is_null(node)) {
        return {}; // a field this one has not: the `method` of Ruby's `read.(1)`
    }
    const auto begin = ts_node_start_byte(node);
    const auto end = ts_node_end_byte(node);
    return begin >= end || end > source.size() ? std::string_view{}
                                               : source.substr(begin, end - begin);
}

/// What `cut` leaves of the text of `node`.
inline std::string_view node_text(TSNode node, std::string_view source, Cut cut) {
    const auto text = node_text(node, source);
    return text.substr(cut.front, text.size() - cut.front - cut.back);
}

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_QUERY_RUNNER_HPP
