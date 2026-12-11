#include "engine/index/doc_mentions.hpp"

#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "engine/core/error.hpp"
#include "engine/index/queries.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <cctype>
#include <tuple>

extern "C" const TSLanguage* tree_sitter_markdown_inline();

namespace ulsp::indexer {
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

/// The span as a code reference: `(args)` dropped, `::` and `#` read as `.`.
std::string normalized(std::string_view span) {
    if (span.ends_with(')')) {
        span = span.substr(0, span.find('('));
    }
    std::string out;
    for (std::size_t i = 0; i < span.size(); ++i) {
        if (span.substr(i, 2) == "::") {
            out += '.';
            ++i;
        } else {
            out += span[i] == '#' ? '.' : span[i];
        }
    }
    return out;
}

bool identifier_path(std::string_view s) {
    return !s.empty() && s.front() != '.' && s.back() != '.' &&
           std::all_of(s.begin(), s.end(), [](char c) {
               return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '.' ||
                      c == '$';
           });
}

bool names(std::string_view span, std::string_view name, std::string_view qualified) {
    const std::string s = normalized(span);
    const std::string q = normalized(qualified);
    return s == name || s == q || (s.size() > q.size() && s.ends_with("." + q));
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

/// Parse the inline grammar over the block's prose, omitting the blockquote
/// and list continuation markers supplied by the block grammar.
void inline_spans(std::string_view source, TSNode block, const std::string& section,
                  std::vector<CodeSpan>& out) {
    std::string prose;
    auto at = ts_node_start_byte(block);
    for (std::uint32_t i = 0; i < ts_node_named_child_count(block); ++i) {
        const auto marker = ts_node_named_child(block, i);
        prose += source.substr(at, ts_node_start_byte(marker) - at);
        at = ts_node_end_byte(marker);
    }
    prose += source.substr(at, ts_node_end_byte(block) - at);
    auto tree = analysis::parse::parse({tree_sitter_markdown_inline(), prose, nullptr, {}}, {});
    if (!tree) {
        throw core::InvariantError("indexer::code_spans",
                                   std::string("inline parse failed: ") + tree.error().what(),
                                   "report it: a parse with no stop token cannot fail");
    }
    analysis::parse::TreeCursor cursor(ts_tree_root_node(tree.value().get()));
    for (;;) {
        const auto node = cursor.node();
        const bool code = std::string_view(ts_node_type(node)) == "code_span";
        if (code && ts_node_named_child_count(node) >= 2) {
            const auto opening = ts_node_named_child(node, 0);
            const auto closing = ts_node_named_child(node, ts_node_named_child_count(node) - 1);
            const auto start = ts_node_end_byte(opening);
            const auto end = ts_node_start_byte(closing);
            const auto before = ts_node_start_byte(opening);
            const auto after = ts_node_end_byte(closing);
            // CommonMark delimiters are complete backtick runs.
            const bool complete = start < end && prose[start] != '`' && prose[end - 1] != '`' &&
                                  (before == 0 || prose[before - 1] != '`') &&
                                  (after == prose.size() || prose[after] != '`') &&
                                  start - before == after - end;
            std::string text;
            for (auto i = start; i < end; ++i) {
                if (prose[i] != '\r' || i + 1 == end || prose[i + 1] != '\n') {
                    text += prose[i] == '\r' || prose[i] == '\n' ? ' ' : prose[i];
                }
            }
            const auto content = trim(text);
            if (complete && !content.empty()) {
                const auto line = ts_node_start_point(block).row + ts_node_start_point(node).row;
                out.push_back({line + 1, std::string(content), section});
            }
        }
        if (!code && ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return;
            }
        }
    }
}

} // namespace

std::vector<CodeSpan> code_spans(std::string_view markdown) {
    // Blocks come from the Markdown grammar (fences in lists and quotes, HTML
    // blocks, indented code); code spans come from the inline grammar.
    static const analysis::parse::Language* const lang =
        analysis::parse::LanguageRegistry::builtin().find("markdown");
    if (lang == nullptr) {
        throw core::InvariantError("indexer::code_spans", "no markdown grammar is registered",
                                   "build with the official markdown plugin");
    }
    auto tree = analysis::parse::parse({lang->ts_language(), markdown, nullptr, {}}, {});
    if (!tree) {
        throw core::InvariantError("indexer::code_spans",
                                   std::string("parsing failed: ") + tree.error().what(),
                                   "report it: a parse with no stop token cannot fail");
    }
    std::vector<CodeSpan> out;
    std::string section;
    analysis::parse::TreeCursor cursor(ts_tree_root_node(tree.value().get()));
    for (;;) {
        const TSNode node = cursor.node();
        const std::string_view type = ts_node_type(node);
        const bool heading = type == "atx_heading" || type == "setext_heading";
        if (heading) {
            section = heading_title(markdown, node);
        }
        if (type == "inline") {
            inline_spans(markdown, node, section, out);
        }
        const bool skip = type == "fenced_code_block" || type == "indented_code_block" ||
                          type == "html_block" || type == "inline";
        if (!skip && ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return out;
            }
        }
    }
}

DocSpans load_doc_spans(const IndexSnapshot& snap, const std::filesystem::path& root,
                        const std::function<bool()>& expired) {
    DocSpans out;
    for (const auto& rec : snap.files()) {
        if (!rec->extracted || rec->extracted->facts().language != "markdown") {
            continue;
        }
        if (expired && expired()) {
            out.complete = false;
            break;
        }
        if (const auto text = workspace::read_text_if_exists(root / rec->path)) {
            out.files.emplace_back(rec->path, code_spans(*text));
        }
    }
    return out;
}

std::vector<DocMention> doc_mentions(const DocSpans& docs, const IndexSnapshot& snap,
                                     analysis::index::Row row, std::size_t limit) {
    std::vector<DocMention> out;
    const auto& t = snap.symbols();
    const std::string_view name = t.name(row);
    const std::string_view qualified = t.qualified_name(row);
    for (const auto& [path, spans] : docs.files) {
        for (const auto& span : spans) {
            if (out.size() >= limit) {
                return out;
            }
            if (names(span.text, name, qualified)) {
                out.push_back({path, span.line, span.section});
            }
        }
    }
    return out;
}

std::string describe_mentions(const std::vector<DocMention>& mentions, std::string_view prefix) {
    if (mentions.empty()) {
        return "";
    }
    std::string out = std::string(prefix) + "docs:";
    for (std::size_t i = 0; i < mentions.size(); ++i) {
        const auto& m = mentions[i];
        out += (i == 0 ? " " : ", ") + m.path + ":" + std::to_string(m.line) +
               (m.section.empty() ? "" : " (" + m.section + ")");
    }
    return out + "\n";
}

std::vector<DocDrift> doc_drift(const DocSpans& docs, const IndexSnapshot& snap) {
    std::vector<DocDrift> out;
    for (const auto& [path, spans] : docs.files) {
        for (const auto& span : spans) {
            const std::string s = normalized(span.text);
            if (!identifier_path(s)) {
                continue;
            }
            const auto dot = s.find('.');
            const bool qualified =
                dot != std::string::npos && !snap.exact(s.substr(0, dot)).empty();
            if (qualified && resolve_symbol(snap, s).empty()) {
                out.push_back({path, span.line, span.text});
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const DocDrift& a, const DocDrift& b) {
        return std::tie(a.path, a.line, a.span) < std::tie(b.path, b.line, b.span);
    });
    return out;
}

} // namespace ulsp::indexer
