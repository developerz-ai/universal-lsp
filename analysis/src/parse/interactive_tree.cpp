#include "analysis/parse/interactive_tree.hpp"

#include "analysis/parse/parser_pool.hpp"

#include <cstring>
#include <string>
#include <utility>

namespace ulsp::analysis::parse {
namespace {

TSPoint point_at(std::string_view text, std::uint32_t byte) {
    TSPoint p{0, 0};
    std::uint32_t line_start = 0;
    for (std::uint32_t i = 0; i < byte; ++i) {
        if (text[i] == '\n') {
            ++p.row;
            line_start = i + 1;
        }
    }
    p.column = byte - line_start;
    return p;
}

bool same_node(TSNode a, TSNode b) {
    return ts_node_symbol(a) == ts_node_symbol(b) &&
           ts_node_start_byte(a) == ts_node_start_byte(b) &&
           ts_node_end_byte(a) == ts_node_end_byte(b) &&
           ts_node_is_missing(a) == ts_node_is_missing(b) &&
           ts_node_is_error(a) == ts_node_is_error(b) &&
           ts_node_child_count(a) == ts_node_child_count(b);
}

core::Cancelled cancelled() {
    return {"parse::InteractiveTree", "stop requested during reparse",
            "none: the next apply or save reparses in full"};
}

} // namespace

bool trees_equal(TSNode a, TSNode b) {
    TreeCursor ca(a);
    TreeCursor cb(b);
    for (;;) {
        if (!same_node(ca.node(), cb.node())) {
            return false;
        }
        if (ts_tree_cursor_goto_first_child(ca.get())) {
            ts_tree_cursor_goto_first_child(cb.get());
            continue;
        }
        for (;;) {
            if (ts_tree_cursor_goto_next_sibling(ca.get())) {
                if (!ts_tree_cursor_goto_next_sibling(cb.get())) {
                    return false;
                }
                break;
            }
            if (!ts_tree_cursor_goto_parent(ca.get())) {
                return true;
            }
            ts_tree_cursor_goto_parent(cb.get());
        }
    }
}

InteractiveTree::InteractiveTree(const TSLanguage* language, std::string text, std::uint32_t every)
    : language_(language), text_(std::move(text)), full_every_(every) {}

core::Result<InteractiveTree> InteractiveTree::open(const TSLanguage* language, std::string text,
                                                    const std::stop_token& stop,
                                                    std::uint32_t full_reparse_every) {
    if (full_reparse_every == 0) {
        throw core::InvariantError("parse::InteractiveTree::open", "full_reparse_every is 0",
                                   "use 1 to always reparse in full");
    }
    InteractiveTree doc(language, std::move(text), full_reparse_every);
    auto parsed = doc.reparse(true, stop);
    if (!parsed) {
        return core::fail(cancelled());
    }
    return doc;
}

core::Result<ReparseKind> InteractiveTree::apply(const TextEdit& edit,
                                                 const std::stop_token& stop) {
    if (edit.begin > edit.end || edit.end > text_.size()) {
        throw core::InvariantError("parse::InteractiveTree::apply",
                                   "edit [" + std::to_string(edit.begin) + ", " +
                                       std::to_string(edit.end) + ") outside text of " +
                                       std::to_string(text_.size()) + " bytes",
                                   "convert and clamp wire ranges at the protocol boundary");
    }
    TSInputEdit input{};
    input.start_byte = edit.begin;
    input.old_end_byte = edit.end;
    input.new_end_byte = edit.begin + static_cast<std::uint32_t>(edit.replacement.size());
    input.start_point = point_at(text_, edit.begin);
    input.old_end_point = point_at(text_, edit.end);
    text_.replace(edit.begin, edit.end - edit.begin, edit.replacement);
    input.new_end_point = point_at(text_, input.new_end_byte);
    ts_tree_edit(tree_.get(), &input);

    ++edits_since_full_;
    return reparse(needs_full_ || edits_since_full_ >= full_every_, stop);
}

core::Result<ReparseKind> InteractiveTree::save(const std::stop_token& stop) {
    return reparse(true, stop);
}

core::Result<ReparseKind> InteractiveTree::reparse(bool full, const std::stop_token& stop) {
    auto parsed = parse({.language = language_,
                         .bytes = text_,
                         .old_tree = full ? nullptr : tree_.get(),
                         .included_ranges = {}},
                        stop);
    if (!parsed) {
        needs_full_ = true;
        return core::fail(cancelled());
    }
    TreeHandle next = std::move(parsed).value();
    // Where an incremental reparse differs from a fresh one, it is in how it
    // recovered from an error (incremental_facts_test: every divergence over
    // 38 000 random edits in 16 languages had one). So a tree with an error in
    // it is never taken from the incremental path: what is extracted from a
    // file must not depend on the edits that led to its text.
    if (!full && ts_node_has_error(ts_tree_root_node(next.get()))) {
        auto fresh = parse(
            {.language = language_, .bytes = text_, .old_tree = nullptr, .included_ranges = {}},
            stop);
        if (!fresh) {
            needs_full_ = true;
            return core::fail(cancelled());
        }
        next = std::move(fresh).value();
        full = true;
        // A diverged incremental tree is replaced by a full parse: it is a new
        // baseline, not an edit on the old one.
        needs_full_ = false;
    }
#if !defined(NDEBUG)
    if (!full) {
        auto fresh = parse(
            {.language = language_, .bytes = text_, .old_tree = nullptr, .included_ranges = {}},
            stop);
        if (!fresh) {
            needs_full_ = true;
            return core::fail(cancelled());
        }
        if (!trees_equal(ts_tree_root_node(next.get()), ts_tree_root_node(fresh.value().get()))) {
            ++divergences_;
            next = std::move(fresh).value();
            // Recovery is a full parse; do not carry the incremental counter
            // over to the tree that replaced the diverged one.
            full = true;
        }
    }
#endif
    tree_ = std::move(next);
    needs_full_ = false;
    if (full) {
        edits_since_full_ = 0;
        return ReparseKind::full;
    }
    return ReparseKind::incremental;
}

} // namespace ulsp::analysis::parse
