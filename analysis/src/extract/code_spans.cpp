#include "code_spans.hpp"

#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "interner.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

extern "C" const TSLanguage* tree_sitter_markdown_inline();

namespace ulsp::analysis::extract::detail {
namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

std::string_view text_of(std::string_view source, TSNode node) {
    const auto begin = ts_node_start_byte(node);
    return source.substr(begin, ts_node_end_byte(node) - begin);
}

/// `## Title` for an ATX heading, `# Title` / `## Title` for a setext one.
std::string heading_title(std::string_view source, TSNode node) {
    std::string_view text = text_of(source, node);
    if (std::string_view(ts_node_type(node)) == "setext_heading") {
        const auto nl = text.find('\n');
        const std::string_view underline =
            trim(text.substr(nl == std::string_view::npos ? 0 : nl + 1));
        return std::string(underline.starts_with('=') ? "#" : "##") + " " +
               std::string(trim(text.substr(0, nl)));
    }
    text = trim(text.substr(0, text.find('\n')));
    std::size_t level = 0;
    while (level < text.size() && text[level] == '#') {
        ++level;
    }
    std::string_view title = trim(text.substr(level));
    while (title.ends_with('#')) {
        title.remove_suffix(1);
    }
    return std::string(text.substr(0, level)) + " " + std::string(trim(title));
}

enum class Step : std::uint8_t {
    into, // this node's children next
    over, // not its children
    stop, // the walk ends here
};

/// Runs `fn` on every node of `root`'s subtree in document order.
template <class Fn>
void walk(TSNode root, Fn&& fn) {
    parse::TreeCursor cursor(root);
    for (;;) {
        const Step step = fn(cursor.node());
        if (step == Step::stop) {
            return;
        }
        if (step == Step::into && ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return;
            }
        }
    }
}

class CodeSpanCollector {
public:
    CodeSpanCollector(FileFacts& facts, std::string_view source, const std::stop_token& stop,
                      std::pmr::memory_resource* scratch)
        : out_(facts.code_spans), source_(source), stop_(stop), intern_(facts.strings, scratch) {}

    bool run(TSNode root) {
        walk(root, [&](TSNode node) {
            stopped_ = stopped_ || stop_.stop_requested();
            if (stopped_) {
                return Step::stop;
            }
            const std::string_view type = ts_node_type(node);
            if (type == "atx_heading" || type == "setext_heading") {
                section_ = heading_title(source_, node);
                section_ref_ = {};
            }
            const bool prose = type == "inline" || type == "pipe_table_cell";
            if (prose) {
                inline_spans(node, type == "pipe_table_cell");
            }
            const bool leaf = prose || type == "fenced_code_block" ||
                              type == "indented_code_block" || type == "html_block";
            return leaf ? Step::over : Step::into;
        });
        return !stopped_;
    }

private:
    /// Parse the inline grammar over the block's prose, omitting the
    /// blockquote and list continuation markers supplied by the block grammar.
    void inline_spans(TSNode block, bool cell) {
        if (text_of(source_, block).find('`') == std::string_view::npos) {
            return;
        }
        prose_.clear();
        auto at = ts_node_start_byte(block);
        for (std::uint32_t i = 0; i < ts_node_named_child_count(block); ++i) {
            const auto marker = ts_node_named_child(block, i);
            prose_ += source_.substr(at, ts_node_start_byte(marker) - at);
            at = ts_node_end_byte(marker);
        }
        prose_ += source_.substr(at, ts_node_end_byte(block) - at);
        if (cell) {
            // In a table `\|` is a pipe, inside a code span too (GFM).
            std::size_t kept = 0;
            for (std::size_t i = 0; i < prose_.size(); ++i) {
                i += std::size_t{std::string_view(prose_).substr(i).starts_with("\\|")};
                prose_[kept++] = prose_[i];
            }
            prose_.resize(kept);
        }
        if (prose_.find('`') == std::string::npos) {
            return;
        }
        code_.clear();
        if (!pair_code(prose_, code_) && !parse_code(prose_, stop_, code_)) {
            stopped_ = true;
            return;
        }
        auto line = ts_node_start_point(block).row;
        std::size_t counted = 0;
        for (const auto& code : code_) {
            line += static_cast<std::uint32_t>(std::count(prose_.begin() + at_offset(counted),
                                                          prose_.begin() + at_offset(code.opening),
                                                          '\n'));
            counted = code.opening;
            add(std::string_view(prose_).substr(code.begin, code.end - code.begin), line);
        }
    }

    static std::ptrdiff_t at_offset(std::size_t i) { return static_cast<std::ptrdiff_t>(i); }

    void add(std::string_view code, std::uint32_t line) {
        text_.clear();
        for (std::size_t i = 0; i < code.size(); ++i) {
            if (code[i] != '\r' || i + 1 == code.size() || code[i + 1] != '\n') {
                text_ += code[i] == '\r' || code[i] == '\n' ? ' ' : code[i];
            }
        }
        const auto content = trim(text_);
        if (content.empty()) {
            return;
        }
        if (section_ref_.length == 0 && !section_.empty()) {
            section_ref_ = intern_(section_);
        }
        out_.text.push_back(intern_(content));
        out_.line.push_back(line);
        out_.section.push_back(section_ref_);
    }

    CodeSpans& out_;
    std::string_view source_;
    const std::stop_token& stop_;
    Interner intern_;
    std::string section_;
    StrRef section_ref_; // `section_`, interned by its first span
    std::string prose_;  // the block being read
    std::vector<InlineCode> code_;
    std::string text_;
    bool stopped_ = false;
};

} // namespace

bool pair_code(std::string_view prose, std::vector<InlineCode>& out) {
    if (prose.find_first_of("<\\$") != std::string_view::npos ||
        prose.find("![") != std::string_view::npos || prose.find("][") != std::string_view::npos) {
        return false;
    }
    for (auto at = prose.find("]("); at != std::string_view::npos; at = prose.find("](", at + 2)) {
        // Up to `)`: a target with parentheses of its own, or a quoted title that
        // may hold a `)`, is the grammar's to read.
        const auto target = prose.substr(at + 2, prose.find(')', at) - at - 2);
        if (target.find_first_of("`(\"'") != std::string_view::npos) {
            return false;
        }
    }
    const auto before = out.size();
    const auto run_end = [&](std::size_t at) {
        return std::min(prose.find_first_not_of('`', at), prose.size());
    };
    for (auto at = prose.find('`'); at != std::string_view::npos;) {
        const auto begin = run_end(at);
        const auto end = prose.find('`', begin);
        constexpr std::size_t longest_run = 255; // the grammar counts in a byte
        if (end == std::string_view::npos || begin - at > longest_run ||
            run_end(end) - end != begin - at) {
            out.resize(before);
            return false;
        }
        out.push_back({at, begin, end});
        at = prose.find('`', run_end(end));
    }
    return true;
}

bool parse_code(std::string_view prose, const std::stop_token& stop, std::vector<InlineCode>& out) {
    const auto tree = parse::parse({tree_sitter_markdown_inline(), prose, nullptr, {}}, stop);
    if (!tree) {
        return false;
    }
    walk(ts_tree_root_node(tree.value().get()), [&](TSNode node) {
        if (std::string_view(ts_node_type(node)) != "code_span") {
            return Step::into;
        }
        const auto children = ts_node_named_child_count(node);
        if (children < 2) {
            return Step::over;
        }
        const auto opening = ts_node_named_child(node, 0);
        const auto closing = ts_node_named_child(node, children - 1);
        const std::size_t start = ts_node_end_byte(opening);
        const std::size_t end = ts_node_start_byte(closing);
        const std::size_t before = ts_node_start_byte(opening);
        const std::size_t after = ts_node_end_byte(closing);
        // CommonMark delimiters are complete backtick runs.
        if (start < end && prose[start] != '`' && prose[end - 1] != '`' &&
            (before == 0 || prose[before - 1] != '`') &&
            (after == prose.size() || prose[after] != '`') && start - before == after - end) {
            out.push_back({before, start, end});
        }
        return Step::over;
    });
    return true;
}

bool code_spans_into(FileFacts& facts, TSNode root, std::string_view source,
                     const std::stop_token& stop, std::pmr::memory_resource* scratch) {
    if (source.find('`') == std::string_view::npos) {
        return true;
    }
    return CodeSpanCollector(facts, source, stop, scratch).run(root);
}

} // namespace ulsp::analysis::extract::detail
