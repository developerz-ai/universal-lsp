// Pattern → tree-sitter query (slice 13 `structural_search`). New beside the
// index queries; uses the analysis parse layer only. A file is parsed once
// for a pattern and its rules, and not at all when a byte search for the
// pattern's literal leaves rules a match out (semgrep's prefilter).
#include "engine/index/structural.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "index/structural_compiled.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <span>
#include <utility>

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

/// A program that a pattern is part of: what stands before it and what after.
struct Form {
    std::string_view open;
    std::string_view close;
};

/// Where a statement, an expression and a member of a class may stand. The first that makes a
/// program of the pattern says what it is. A call without its `;` is no statement in C, C++,
/// Java and C#, and an expression after `return`. (`_` is no name in Java.)
constexpr std::array forms{
    Form{"", ""},
    Form{"package p\nfunc f() {\n", "\n}\n"},
    Form{"void f() {\n", "\n}\n"},
    Form{"class C { void f() {\n", "\n} }\n"},
    Form{"fn f() {\n", "\n}\n"},
    Form{"function f() {\n", "\n}\n"},
    Form{"void f() { return\n", "\n; }\n"},
    Form{"class C { void f() { return\n", "\n; } }\n"},
    Form{"class C {\n", "\n}\n"},
};
/// Without its tag PHP is a text to print, whatever it says.
constexpr std::array php_forms{
    Form{"<?php\n", ""},
    Form{"<?php\nfunction f() {\n", "\n}\n"},
    Form{"<?php\nfunction f() { return\n", "\n; }\n"},
    Form{"<?php\nclass C {\n", "\n}\n"},
};

std::span<const Form> forms_of(std::string_view language, std::string_view pattern) {
    return language == "php" && pattern.find("<?") == std::string_view::npos
               ? std::span<const Form>(php_forms)
               : std::span<const Form>(forms);
}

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
    /// A token has a metavariable in it and is not one: `"to $X"`, or a whole text where the
    /// language has no code. Nothing could match it.
    bool inside_a_token = false;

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
            inside_a_token = inside_a_token || t.find(single_prefix) != std::string_view::npos ||
                             t.find(multi_prefix) != std::string_view::npos;
            return "(" + std::string(ts_node_type(n)) + ") @" + cap;
        }
        std::vector<Item> items;
        auto children = analysis::parse::children(n);
        for (auto it = children.begin(); it != children.end(); ++it) {
            const TSNode child = *it;
            const char* field = it.field();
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

StructuralPattern::StructuralPattern(const analysis::parse::Language& language,
                                     std::string_view pattern)
    : language_(language), compiled_(std::make_unique<Compiled>()) {
    const std::string prepared = prepare(pattern);
    const auto first = prepared.find_first_not_of(" \t\r\n");
    const auto last = prepared.find_last_not_of(" \t\r\n");
    if (first == std::string::npos) {
        throw PatternError("the pattern is empty", "pass code such as `foo($X)`");
    }
    std::optional<PatternError> refused; // by the first form that made a program of it
    const auto refuse = [&](const std::string& problem, std::string fix) {
        if (!refused) {
            refused.emplace("the pattern `" + std::string(pattern) + "` " + problem,
                            std::move(fix));
        }
    };
    for (const auto& [open, close] : forms_of(language.id(), pattern)) {
        const std::string program = std::string(open) + prepared + std::string(close);
        auto tree = analysis::parse::parse({language.ts_language(), program, nullptr, {}}, {});
        if (!tree) {
            continue;
        }
        const TSNode root = ts_tree_root_node(tree.value().get());
        if (ts_node_has_error(root)) {
            continue;
        }
        const auto begin = static_cast<std::uint32_t>(open.size() + first);
        const auto end = static_cast<std::uint32_t>(open.size() + last + 1);
        TSNode node = ts_node_descendant_for_byte_range(root, begin, end);
        while (!ts_node_is_named(node) && !ts_node_is_null(ts_node_parent(node))) {
            node = ts_node_parent(node);
        }
        if (ts_node_start_byte(node) != begin || ts_node_end_byte(node) != end) {
            refuse("is not one syntax node (it covers " + std::string(ts_node_type(node)) +
                       " partially)",
                   "search for one expression, statement or definition at a time");
            continue;
        }
        Generator gen{program, {}, {}, {}, {}, 0};
        source_ = gen.node(node) + " @" + std::string(match_capture);
        if (gen.inside_a_token) {
            refuse("has a metavariable inside of a token (" + std::string(ts_node_type(node)) +
                       "), where it stands for nothing",
                   "let $X be a whole name, string or expression");
            continue;
        }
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
    if (refused) {
        throw PatternError(*refused);
    }
    throw PatternError("the pattern `" + std::string(pattern) + "` does not parse as " +
                           std::string(language.id()),
                       "write valid " + std::string(language.id()) +
                           " code, with $X for one node and $$$ for any run of nodes. A part of a "
                           "statement (`except`, `else`, `case`) needs the statement around it");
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
    return compiled_->collect(ts_tree_root_node(tree.value().get()), text, limit, stop,
                              Compiled::Bindings::text);
}

} // namespace ulsp::indexer
