#include "engine/index/recent_trees.hpp"

#include "analysis/extract/skip_policy.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "engine/core/hash.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ulsp::indexer {
namespace {

using analysis::parse::InteractiveTree;

core::Cancelled cancelled() {
    return {"indexer::RecentTrees", "stop requested during the parse",
            "none: the file stays pending and is extracted again"};
}

// The built-in Python queries and type rules have no consumers of ordinary
// module-tail comments. Keep syntax-looking and tool directive text on the
// normal path, and require column zero and a complete line.
bool ordinary_tail(std::string_view text, bool at_line_start) {
    constexpr std::string_view comment_chars =
        " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
    while (!text.empty()) {
        const auto end = text.find('\n');
        if (end == std::string_view::npos) {
            return false;
        }
        const auto line = text.substr(0, end);
        if (line.find_first_not_of(" \t") != std::string_view::npos) {
            if (!at_line_start || !line.starts_with("# ")) {
                return false;
            }
            const auto comment = line.substr(2);
            const auto separator = comment.find(' ');
            if (separator == 0 || separator == std::string_view::npos ||
                comment.find_first_not_of(comment_chars) != std::string_view::npos) {
                return false;
            }
            const auto head = comment.substr(0, separator);
            for (const std::string_view directive :
                 {"type", "coding", "encoding", "pragma", "noqa", "nosec", "fmt", "isort", "ruff",
                  "pylint", "pyright", "mypy", "flake8", "cython", "region", "endregion"}) {
                if (head == directive) {
                    return false;
                }
            }
        }
        at_line_start = true;
        text.remove_prefix(end + 1);
    }
    return true;
}

std::vector<TSNode> statements(TSNode root) {
    std::vector<TSNode> out;
    analysis::parse::TreeCursor cursor(root);
    if (ts_tree_cursor_goto_first_child(cursor.get())) {
        do {
            const auto node = cursor.node();
            if (!ts_node_is_extra(node)) {
                out.push_back(node);
            }
        } while (ts_tree_cursor_goto_next_sibling(cursor.get()));
    }
    return out;
}

std::optional<std::uint32_t> tail_start(std::span<const TSNode> before, std::string_view old,
                                        std::string_view next) {
    const auto start = before.empty() ? 0U : ts_node_end_byte(before.back());
    if (start > old.size() || !next.starts_with(old.substr(0, start))) {
        return std::nullopt;
    }
    const bool line_start = start == 0 || old[start - 1] == '\n';
    if (!ordinary_tail(old.substr(start), line_start) ||
        !ordinary_tail(next.substr(start), line_start)) {
        return std::nullopt;
    }
    return start;
}

bool facts_in_prefix(const analysis::extract::FileFacts& facts, std::uint32_t cut) {
    const auto ranges = [cut](const auto& column) {
        return std::ranges::all_of(column, [cut](const auto& r) { return r.bytes.end <= cut; });
    };
    const auto spans = [cut](const auto& column) {
        return std::ranges::all_of(column, [cut](const auto& span) { return span.end <= cut; });
    };
    return ranges(facts.defs.range) && ranges(facts.defs.name_range) &&
           spans(facts.defs.signature) && spans(facts.defs.doc) && ranges(facts.refs.range) &&
           ranges(facts.imports.range) && ranges(facts.literals.range) &&
           ranges(facts.tests.range) && facts.namespace_directives.size() == 0;
}

bool same_statements(std::span<const TSNode> before, TSNode root) {
    if (ts_node_has_error(root)) {
        return false;
    }
    const auto after = statements(root);
    return std::ranges::equal(before, after, [](TSNode a, TSNode b) {
        if (a.id == b.id) {
            const auto a_start = ts_node_start_point(a);
            const auto b_start = ts_node_start_point(b);
            return ts_node_symbol(a) == ts_node_symbol(b) &&
                   ts_node_start_byte(a) == ts_node_start_byte(b) &&
                   ts_node_end_byte(a) == ts_node_end_byte(b) && a_start.row == b_start.row &&
                   a_start.column == b_start.column;
        }
        return analysis::parse::trees_equal(a, b);
    });
}

bool prior_matches(const RecordPtr& previous, const std::string& path,
                   const analysis::parse::Language& language,
                   const analysis::extract::ExtractContext& context, std::string_view old) {
    if (!previous || previous->path != path || previous->is_config() || language.id() != "python") {
        return false;
    }
    const auto& builtin = analysis::parse::LanguageRegistry::builtin();
    if (context.registry != &builtin || &language != builtin.find_by_name("python")) {
        return false;
    }
    const auto& ex = *previous->extracted;
    if (!ex.decoded() || !ex.failure.empty() || ex.summary().unparsed ||
        ex.summary().syntax_errors || ex.key.extractor_version != language.extractor_version() ||
        ex.key.content != previous->content || ex.key.content != core::hash128(old)) {
        return false;
    }
    return !ex.facts().partial && ex.digests().size() == ex.summary().defs;
}

} // namespace

analysis::parse::TextEdit edit_between(std::string_view old_text, std::string_view next) {
    const auto inside = [](std::string_view text, std::size_t at) {
        return at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0U) == 0x80U;
    };
    const auto [o, n] = std::ranges::mismatch(old_text, next);
    auto prefix = static_cast<std::size_t>(o - old_text.begin());
    // Both ends on character boundaries in both texts (é -> ê shares its lead
    // byte): an internal offset never lands inside a character.
    while (prefix > 0 && (inside(old_text, prefix) || inside(next, prefix))) {
        --prefix;
    }
    const std::size_t room = std::min(old_text.size(), next.size()) - prefix;
    std::size_t suffix = 0;
    while (suffix < room &&
           old_text[old_text.size() - 1 - suffix] == next[next.size() - 1 - suffix]) {
        ++suffix;
    }
    while (suffix > 0 &&
           (inside(old_text, old_text.size() - suffix) || inside(next, next.size() - suffix))) {
        --suffix;
    }
    return {static_cast<std::uint32_t>(prefix),
            static_cast<std::uint32_t>(old_text.size() - suffix),
            next.substr(prefix, next.size() - suffix - prefix)};
}

RecentTrees::RecentTrees(std::size_t capacity, std::size_t max_bytes)
    : capacity_(capacity), max_bytes_(max_bytes) {
    if (capacity_ == 0) {
        throw core::InvariantError("indexer::RecentTrees", "capacity 0",
                                   "retain at least one tree, or do not construct one");
    }
}

std::size_t RecentTrees::size() const {
    const std::scoped_lock lock(mutex_);
    return entries_.size();
}

RecentTrees::Extraction RecentTrees::extract(const std::string& path,
                                             const analysis::parse::Language& language,
                                             std::string_view bytes,
                                             const analysis::extract::ExtractContext& context,
                                             const RecordPtr& previous) {
    std::optional<Entry> held;
    {
        const std::scoped_lock lock(mutex_);
        if (auto node = entries_.extract(path);
            !node.empty() && node.mapped().language == &language) {
            held.emplace(std::move(node.mapped()));
        }
    }
    if (analysis::extract::classify(bytes, context.skip) != analysis::extract::SkipReason::none) {
        return {analysis::extract::extract_file_facts(language, bytes, context), false};
    }
    bool incremental = false;
    bool reuse = false;
    if (held) {
        analysis::parse::TreeHandle before;
        std::vector<TSNode> old_statements;
        bool candidate = false;
        const auto old = held->tree.text();
        if (prior_matches(previous, path, language, context, old) &&
            !ts_node_has_error(ts_tree_root_node(held->tree.tree()))) {
            before = held->tree.copy_tree();
            old_statements = statements(ts_tree_root_node(before.get()));
            const auto cut = tail_start(old_statements, old, bytes);
            candidate = cut && facts_in_prefix(previous->extracted->facts(), *cut);
        }
        auto reparsed = held->tree.apply(edit_between(old, bytes), context.stop);
        if (!reparsed) {
            return {core::fail(cancelled()), false};
        }
        incremental = reparsed.value() == analysis::parse::ReparseKind::incremental;
        reuse = candidate && incremental && !context.stop.stop_requested() &&
                same_statements(old_statements, ts_tree_root_node(held->tree.tree()));
    } else {
        auto opened =
            InteractiveTree::open(language.ts_language(), std::string(bytes), context.stop);
        if (!opened) {
            return {core::fail(cancelled()), false};
        }
        held.emplace(Entry{&language, std::move(opened).value(), 0});
    }
    auto facts =
        reuse ? core::Result<analysis::extract::FileFacts>(previous->extracted->facts())
              : analysis::extract::extract_from_tree(language, held->tree.tree(), bytes, context);
    Extraction out{std::move(facts), incremental, reuse};
    if (bytes.size() <= max_bytes_) {
        const std::scoped_lock lock(mutex_);
        held->used = ++clock_;
        entries_.insert_or_assign(path, std::move(*held));
        while (entries_.size() > capacity_) {
            entries_.erase(std::ranges::min_element(entries_, {},
                                                    [](const auto& e) { return e.second.used; }));
        }
    }
    return out;
}

} // namespace ulsp::indexer
