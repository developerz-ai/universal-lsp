#include "analysis/parse/query_runner.hpp"

#include "analysis/grammars.hpp"
#include "analysis/parse/analyzed_queries.hpp"
#include "analysis/parse/leading_runs.hpp"
#include "analysis/parse/locals.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_analysis.h"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"
#include "query_predicates.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <locale>
#include <string>
#include <utility>

namespace ulsp::analysis::parse {
namespace {

std::string_view query_error_name(TSQueryError error) {
    switch (error) {
    case TSQueryErrorSyntax:
        return "syntax error";
    case TSQueryErrorNodeType:
        return "unknown node type";
    case TSQueryErrorField:
        return "unknown field";
    case TSQueryErrorCapture:
        return "unknown capture";
    case TSQueryErrorStructure:
        return "impossible pattern structure";
    case TSQueryErrorLanguage:
        return "incompatible language";
    case TSQueryErrorNone:
        break;
    }
    return "error";
}

/// What the build found out about this query; empty when it did not see it (an installed
/// plugin's, a structural search): tree-sitter then analyzes it here and now.
std::string_view known_analysis(const TSLanguage* language, std::string_view text) {
    const auto all = analyzed_queries();
    const auto it = std::ranges::find_if(all, [&, hash = core::hash64(text)](const auto& query) {
        return query.text == hash && find_grammar(query.grammar)->language == language;
    });
    return it == all.end() ? std::string_view{} : it->analysis;
}

bool is_word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-';
}

bool is_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/// Whether `[aA]`, a letter in either case, is at `at`.
bool either_case(std::string_view re, std::size_t at) {
    const auto part = re.substr(at, 4);
    return part.size() == 4 && part[0] == '[' && part[1] >= 'a' && part[1] <= 'z' &&
           part[2] == part[1] - 'a' + 'A' && part[3] == ']';
}

struct Alternatives {
    TextSet texts;
    bool any_case = false; // Predicate::any_case
};

// `^(a|b|c)$` and `^abc$` are literal sets; matching them through std::regex on
// every call reference costs more than the rest of the extraction. So is `^[sS][eE][tT]$`, and
// a regex tries each of the 256 characters on each of its classes as it is compiled.
std::optional<Alternatives> literal_alternatives(std::string_view re) {
    if (re.size() < 2 || re.front() != '^' || re.back() != '$') {
        return std::nullopt;
    }
    re = re.substr(1, re.size() - 2);
    const bool grouped = re.size() >= 2 && re.front() == '(' && re.back() == ')';
    if (grouped) {
        re = re.substr(1, re.size() - 2);
    }
    Alternatives out;
    std::string text;
    bool one_case = false; // a letter is written in the one it has to be in
    for (std::size_t i = 0; i <= re.size(); ++i) {
        if (i == re.size() || re[i] == '|') {
            if (text.empty() || (i != re.size() && !grouped)) { // `^a|b$` begins so, or ends so
                return std::nullopt;
            }
            out.texts.insert(std::exchange(text, {}));
        } else if (either_case(re, i)) {
            text += re[i + 1];
            out.any_case = true;
            i += 3;
        } else if (is_word(re[i])) {
            text += re[i];
            one_case = one_case || is_letter(re[i]);
        } else {
            return std::nullopt;
        }
    }
    return out.any_case && one_case ? std::nullopt : std::optional(std::move(out));
}

// libstdc++'s ctype<char>::narrow caches each character's result on first use,
// a plain write into the shared facet; std::regex's scanner narrows every
// character it reads. Queries compile on whichever worker needs them first, so
// two compiles race on that cache (GCC PR 77704). Filling it once, before the
// first compile, leaves every later call a read.
void fill_narrow_cache() {
    static const bool filled = [] {
        // Keep the locale alive: use_facet's reference is owned by it, and the
        // temporary in use_facet(...) would leave it dangling under GCC 13.
        const std::locale loc;
        const auto& ctype = std::use_facet<std::ctype<char>>(loc);
        for (int c = 1; c <= std::numeric_limits<unsigned char>::max(); ++c) {
            (void)ctype.narrow(static_cast<char>(c), '\0');
        }
        return true;
    }();
    (void)filled;
}

std::regex compile_regex(std::string_view pattern, const std::string& what) {
    fill_narrow_cache();
    try {
        return std::regex(pattern.begin(), pattern.end(),
                          std::regex::ECMAScript | std::regex::optimize);
    } catch (const std::regex_error& error) {
        throw core::ConfigError("parse::CompiledQuery",
                                what + ": regex '" + std::string(pattern) +
                                    "' does not compile: " + error.what(),
                                "rewrite the predicate's regex in ECMAScript syntax");
    }
}

// Thread-local guard: the query cursor is one per thread and one run at a time.
thread_local bool g_cursor_busy = false;

class CursorLease {
public:
    CursorLease() {
        if (g_cursor_busy) {
            throw core::InvariantError("parse::run_query",
                                       "query run started inside another run on the same thread",
                                       "collect matches first, then run the next query");
        }
        g_cursor_busy = true;
    }

    ~CursorLease() { g_cursor_busy = false; }

    CursorLease(const CursorLease&) = delete;
    CursorLease& operator=(const CursorLease&) = delete;
    CursorLease(CursorLease&&) = delete;
    CursorLease& operator=(CursorLease&&) = delete;
};

bool progress_stop(TSQueryCursorState* state) {
    return static_cast<const std::stop_token*>(state->payload)->stop_requested() ||
           TimeLimit::reached();
}

} // namespace

CompiledQuery::CompiledQuery(const TSLanguage* language, std::string_view source, std::string what)
    : what_(std::move(what)) {
    const auto lifted = lift_leading_runs(source, language);
    std::uint32_t error_offset = 0;
    TSQueryError error = TSQueryErrorNone;
    const auto known = known_analysis(language, lifted.text);
    query_.reset(ts_query_new_analyzed(
        language, lifted.text.data(), static_cast<std::uint32_t>(lifted.text.size()), known.data(),
        static_cast<std::uint32_t>(known.size()), &error_offset, &error));
    if (query_ == nullptr) {
        const auto line_start = source.rfind('\n', error_offset);
        const auto context =
            source.substr(line_start == std::string_view::npos ? 0 : line_start + 1, 60);
        throw core::ConfigError("parse::CompiledQuery",
                                what_ + ": " + std::string(query_error_name(error)) + " at byte " +
                                    std::to_string(error_offset) + " near '" +
                                    std::string(context.substr(0, context.find('\n'))) + "'",
                                "fix the query against the grammar's node-types.json");
    }
    const auto captures = ts_query_capture_count(query_.get());
    capture_names_.reserve(captures);
    for (std::uint32_t i = 0; i < captures; ++i) {
        std::uint32_t length = 0;
        const char* name = ts_query_capture_name_for_id(query_.get(), i, &length);
        capture_names_.emplace_back(name, length);
    }
    const auto patterns = ts_query_pattern_count(query_.get());
    patterns_.resize(patterns);
    for (std::uint32_t i = 0; i < patterns; ++i) {
        read_predicates(i, language);
    }
    read_leads(lifted.runs);
}

void CompiledQuery::read_leads(std::span<const LeadingRun> runs) {
    std::uint32_t pattern = 0;
    for (const auto& run : runs) {
        while (pattern < patterns_.size() &&
               ts_query_start_byte_for_pattern(query_.get(), pattern) < run.pattern_start) {
            ++pattern;
        }
        if (pattern == patterns_.size() ||
            ts_query_start_byte_for_pattern(query_.get(), pattern) != run.pattern_start) {
            throw core::InvariantError(
                "parse::CompiledQuery",
                what_ + ": no pattern starts at byte " + std::to_string(run.pattern_start) +
                    ", where a leading run was lifted",
                "make parse/query_scanner.hpp read patterns where tree-sitter does");
        }
        patterns_[pattern].lead = {.capture = capture_id(run.capture), .type = run.node_type};
    }
}

void CompiledQuery::read_predicates(std::uint32_t pattern, const TSLanguage* language) {
    std::uint32_t count = 0;
    const TSQueryPredicateStep* steps =
        ts_query_predicates_for_pattern(query_.get(), pattern, &count);
    const std::span<const TSQueryPredicateStep> all(steps, count);
    auto string_of = [&](const TSQueryPredicateStep& step) {
        std::uint32_t length = 0;
        const char* s = ts_query_string_value_for_id(query_.get(), step.value_id, &length);
        return std::string(s, length);
    };
    auto fail = [&](const std::string& problem) {
        return core::ConfigError("parse::CompiledQuery",
                                 what_ + ": pattern " + std::to_string(pattern) + ": " + problem,
                                 "use a predicate query_runner implements, or implement it there");
    };

    std::size_t i = 0;
    while (i < all.size()) {
        std::vector<TSQueryPredicateStep> args;
        const std::string name = string_of(all[i]);
        for (++i; i < all.size() && all[i].type != TSQueryPredicateStepTypeDone; ++i) {
            args.push_back(all[i]);
        }
        ++i; // the Done step
        auto capture_arg = [&](std::size_t k) {
            if (k >= args.size() || args[k].type != TSQueryPredicateStepTypeCapture) {
                throw fail("#" + name + " argument " + std::to_string(k + 1) +
                           " must be a capture");
            }
            return args[k].value_id;
        };
        auto string_arg = [&](std::size_t k) {
            if (k >= args.size() || args[k].type != TSQueryPredicateStepTypeString) {
                throw fail("#" + name + " argument " + std::to_string(k + 1) + " must be a string");
            }
            return string_of(args[k]);
        };

        Predicate p;
        if (name == "eq?" || name == "not-eq?" || name == "any-eq?") {
            p.op = name == "not-eq?" ? PredicateOp::not_eq_ : PredicateOp::eq;
            p.capture = capture_arg(0);
            if (args.size() > 1 && args[1].type == TSQueryPredicateStepTypeCapture) {
                p.other_capture = args[1].value_id;
            } else {
                p.literals.insert(string_arg(1));
            }
        } else if (name == "match?" || name == "not-match?" || name == "any-match?" ||
                   name == "lua-match?" || name == "not-lua-match?") {
            const bool negated = name == "not-match?" || name == "not-lua-match?";
            p.op = negated ? PredicateOp::not_match : PredicateOp::match;
            p.capture = capture_arg(0);
            const auto re = name.find("lua-") == std::string::npos
                                ? string_arg(1)
                                : lua_pattern_to_regex(string_arg(1));
            if (auto literals = literal_alternatives(re)) {
                p.literals = std::move(literals->texts);
                p.any_case = literals->any_case;
            } else {
                p.regex = compile_regex(re, what_);
            }
        } else if (name == "any-of?" || name == "not-any-of?") {
            p.op = name == "any-of?" ? PredicateOp::any_of : PredicateOp::not_any_of;
            p.capture = capture_arg(0);
            for (std::size_t k = 1; k < args.size(); ++k) {
                p.literals.insert(string_arg(k));
            }
        } else if (name == "is?" || name == "is-not?") {
            if (string_arg(0) != "local") {
                throw fail("#" + name + " " + string_arg(0) + " is not supported (only 'local')");
            }
            p.op = name == "is?" ? PredicateOp::is_local : PredicateOp::is_not_local;
            // `(#is-not? local @callee)` tests that capture; with none named, @name.
            p.capture = args.size() > 1 ? capture_arg(1) : capture_id("name");
        } else if (name == "has-ancestor?" || name == "not-has-ancestor?" ||
                   name == "has-parent?" || name == "not-has-parent?") {
            p.op = name == "has-ancestor?"       ? PredicateOp::has_ancestor
                   : name == "not-has-ancestor?" ? PredicateOp::not_has_ancestor
                   : name == "has-parent?"       ? PredicateOp::has_parent
                                                 : PredicateOp::not_has_parent;
            p.capture = capture_arg(0);
            for (std::size_t k = 1; k < args.size(); ++k) {
                p.literals.insert(string_arg(k));
            }
        } else if (name == "has-field?") {
            p.op = PredicateOp::has_field;
            p.capture = capture_arg(0);
            for (std::size_t k = 1; k < args.size(); ++k) {
                const auto field = string_arg(k);
                if (ts_language_field_id_for_name(language, field.data(),
                                                  static_cast<std::uint32_t>(field.size())) == 0) {
                    throw fail("#has-field? " + field + ": the grammar has no such field");
                }
                p.literals.insert(field);
            }
        } else if (name == "has-ancestor-through?") {
            if (args.size() < 3) {
                throw fail("#" + name +
                           " needs a capture, the node type to pass and at least "
                           "one ancestor type");
            }
            p.op = PredicateOp::has_ancestor_through;
            p.capture = capture_arg(0);
            p.through = string_arg(1);
            for (std::size_t k = 2; k < args.size(); ++k) {
                p.literals.insert(string_arg(k));
            }
        } else if (name == "select-adjacent!" || name == "set-adjacent!") {
            p.op = PredicateOp::select_adjacent;
            p.capture = capture_arg(0);
            p.other_capture = capture_arg(1);
        } else if (name == "strip!") {
            p.op = PredicateOp::strip;
            p.capture = capture_arg(0);
            p.regex = compile_regex(string_arg(1), what_);
        } else if (name == "set!") {
            const std::size_t k =
                !args.empty() && args[0].type == TSQueryPredicateStepTypeCapture ? 1 : 0;
            patterns_[pattern].properties.push_back(
                {string_arg(k), k + 1 < args.size() ? string_arg(k + 1) : std::string{}});
            continue;
        } else {
            throw fail("unknown predicate #" + name);
        }
        patterns_[pattern].predicates.push_back(std::move(p));
    }
}

std::uint32_t CompiledQuery::capture_id(std::string_view name) const noexcept {
    const auto it = std::ranges::find(capture_names_, name);
    return it == capture_names_.end() ? kNoCapture
                                      : static_cast<std::uint32_t>(it - capture_names_.begin());
}

bool CompiledQuery::uses_locals() const noexcept {
    return capture_id("reference.local") != kNoCapture ||
           std::ranges::any_of(patterns_, [](const Pattern& p) {
               return std::ranges::any_of(p.predicates, [](const Predicate& pred) {
                   return pred.op == PredicateOp::is_local || pred.op == PredicateOp::is_not_local;
               });
           });
}

void CompiledQuery::disable_patterns_of(std::span<const std::string_view> names) {
    std::vector<std::uint32_t> kept; // the captures a pattern is worth running for
    for (std::uint32_t id = 0; id < capture_count(); ++id) {
        const auto name = capture_name(id);
        if (!name.starts_with('_') && std::ranges::find(names, name) == names.end()) {
            kept.push_back(id);
        }
    }
    for (std::uint32_t pattern = 0; pattern < pattern_count(); ++pattern) {
        if (std::ranges::none_of(kept, [&](std::uint32_t id) {
                return ts_query_capture_quantifier_for_id(query_.get(), pattern, id) !=
                       TSQuantifierZero;
            })) {
            ts_query_disable_pattern(query_.get(), pattern);
        }
    }
}

std::uint32_t CompiledQuery::first_pattern_from(std::size_t offset) const {
    std::uint32_t pattern = 0;
    while (pattern < patterns_.size() &&
           ts_query_start_byte_for_pattern(query_.get(), pattern) < offset) {
        ++pattern;
    }
    return pattern;
}

std::optional<std::string_view> CompiledQuery::property(std::uint32_t pattern,
                                                        std::string_view key) const {
    for (const auto& p : patterns_.at(pattern).properties) {
        if (p.key == key) {
            return p.value;
        }
    }
    return std::nullopt;
}

std::string CompiledQuery::strip(std::uint32_t pattern, std::uint32_t capture,
                                 std::string_view text) const {
    std::string out(text);
    for (const auto& p : patterns_.at(pattern).predicates) {
        if (p.op == PredicateOp::strip && p.capture == capture && p.regex) {
            out = std::regex_replace(out, *p.regex, "");
        }
    }
    return out;
}

Cut CompiledQuery::cut(std::uint32_t pattern, std::uint32_t capture, std::string_view text) const {
    using Matches = std::regex_iterator<std::string_view::const_iterator>;
    Cut out;
    for (const auto& p : patterns_.at(pattern).predicates) {
        if (p.op != PredicateOp::strip || p.capture != capture || !p.regex) {
            continue;
        }
        // One pattern may take both ends off: `^"|"$`.
        std::uint32_t front = 0;
        std::uint32_t back = 0;
        for (Matches match(text.begin(), text.end(), *p.regex); match != Matches{}; ++match) {
            const auto length = static_cast<std::uint32_t>(match->length());
            if (match->position() == 0) {
                front = length;
            } else if (match->suffix().length() == 0) {
                back = length;
            }
        }
        text = text.substr(front, text.size() - front - back);
        out.front += front;
        out.back += back;
    }
    return out;
}

RunResult run_query(const CompiledQuery& query, TSNode root, std::string_view source,
                    const RunOptions& options, MatchFn on_match, const void* context) {
    const CursorLease lease;
    TSQueryCursor* cursor = thread_query_cursor(options.match_limit);
    std::stop_token token = options.stop;
    TSQueryCursorOptions cursor_options{};
    cursor_options.payload = &token;
    cursor_options.progress_callback = &progress_stop;
    // tree-sitter keeps the depth a match started at in 16 bits. One started deeper is
    // never found or dropped: each node of a path of 230 000 segments left one behind,
    // and every later node looked at them all.
    constexpr std::uint32_t deepest = std::numeric_limits<std::uint16_t>::max();
    ts_query_cursor_set_byte_range(cursor, options.from, options.to); // it outlives the run
    ts_query_cursor_set_max_start_depth(cursor, std::min(options.max_start_depth, deepest));
    ts_query_cursor_exec_with_options(cursor, query.get(), root, &cursor_options);

    RunResult result;
    std::vector<Capture> captures;
    std::optional<LeadingRunIndex> leads; // built by the first match that needs it
    detail::Ancestors ancestors;
    TSQueryMatch match{};
    while (ts_query_cursor_next_match(cursor, &match)) {
        if (token.stop_requested() || TimeLimit::reached()) {
            break;
        }
        captures.clear();
        for (const auto& c : std::span(match.captures, match.capture_count)) {
            captures.push_back({c.index, c.node});
        }
        if (const auto& lead = query.lead(match.pattern_index); lead.capture != kNoCapture) {
            if (!leads) {
                leads.emplace(root);
            }
            leads->put(lead.capture, lead.type, captures);
        }
        const auto predicates = query.predicates(match.pattern_index);
        const bool ok = std::ranges::all_of(predicates, [&](const Predicate& p) {
            return detail::satisfies(p, captures, source, options.locals, ancestors);
        });
        if (!ok) {
            continue;
        }
        for (const auto& p : predicates) {
            if (p.op == PredicateOp::select_adjacent) {
                detail::select_adjacent(p, captures);
            }
        }
        on_match(context, Match{match.pattern_index, captures});
    }
    result.cancelled = token.stop_requested() || TimeLimit::reached();
    result.exceeded_match_limit = ts_query_cursor_did_exceed_match_limit(cursor);
    return result;
}

} // namespace ulsp::analysis::parse
