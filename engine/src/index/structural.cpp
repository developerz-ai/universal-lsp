// Pattern → tree-sitter query (slice 13 `structural_search`). New beside the
// index queries; uses the analysis parse layer only.
#include "engine/index/structural.hpp"

#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <optional>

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
        Generator gen{program, {}, {}, {}, 0};
        source_ = gen.node(node) + " @" + std::string(match_capture);
        for (const auto& p : gen.predicates) {
            source_ += "\n" + p;
        }
        source_ = "(" + source_ + ")";
        root_type_ = ts_node_type(node);
        metavariables_ = std::move(gen.metavariables);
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

std::vector<StructuralPattern::Match> StructuralPattern::find(std::string_view text,
                                                              std::size_t limit,
                                                              const std::stop_token& stop) const {
    std::vector<Match> out;
    auto tree = analysis::parse::parse({language_.ts_language(), text, nullptr, {}}, stop);
    if (!tree) {
        return out;
    }
    const auto& query = *compiled_->query;
    analysis::parse::RunOptions options;
    options.stop = stop;
    analysis::parse::run_query(
        query, ts_tree_root_node(tree.value().get()), text, options,
        [&](const analysis::parse::Match& m) {
            if (out.size() >= limit) {
                return;
            }
            Match found;
            for (const auto& c : m.captures) {
                if (c.id == compiled_->match) {
                    found.start_byte = ts_node_start_byte(c.node);
                    found.end_byte = ts_node_end_byte(c.node);
                    found.start_line = ts_node_start_point(c.node).row;
                    found.end_line = ts_node_end_point(c.node).row;
                    continue;
                }
                const std::string_view name = query.capture_name(c.id);
                if (!name.starts_with('_') && name.find("__") == std::string_view::npos) {
                    found.bindings.push_back(
                        {std::string(name), std::string(node_text(c.node, text))});
                }
            }
            out.push_back(std::move(found));
        });
    return out;
}

} // namespace ulsp::indexer
