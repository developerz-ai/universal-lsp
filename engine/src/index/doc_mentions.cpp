#include "engine/index/doc_mentions.hpp"

#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "engine/core/error.hpp"
#include "engine/index/queries.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <cctype>
#include <set>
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

bool word_char(char c) {
    const auto u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_' || u >= 0x80;
}

/// The run of identifier characters `s` ends with, "" when it ends otherwise.
std::string_view last_word(std::string_view s) {
    const auto begin = std::find_if_not(s.rbegin(), s.rend(), word_char).base();
    return {begin, s.end()};
}

/// The longest run of identifier characters in `s`, "" when it has none.
std::string_view longest_word(std::string_view s) {
    std::string_view best;
    for (auto at = s.begin(); at != s.end();) {
        const auto begin = std::find_if(at, s.end(), word_char);
        at = std::find_if_not(begin, s.end(), word_char);
        if (at - begin > static_cast<std::ptrdiff_t>(best.size())) {
            best = {begin, at};
        }
    }
    return best;
}

/// Whether a span whose reference ends where `rest` begins can close: at the
/// next backtick, or at one after `)` when `rest` is an argument list. Between
/// them only spaces, line ends and the `>` of a quoted line may stand.
/// Looks `max_arguments` far: past that the answer is yes, and the parse decides.
bool can_close(std::string_view rest) {
    constexpr std::string_view skipped = " \t\r\n>";
    constexpr std::size_t max_arguments = 4096;
    if (!rest.starts_with('(')) {
        const auto at = rest.find_first_not_of(skipped);
        return at != std::string_view::npos && rest[at] == '`';
    }
    char last = '(';
    bool blank = false; // only spaces since the last line end: a block ends there
    for (const char c : rest.substr(0, max_arguments)) {
        if (c == '\n') {
            if (blank) {
                return false;
            }
            blank = true;
        } else if (c != ' ' && c != '\t' && c != '\r') {
            blank = false;
            if (c == '`' && last == ')') {
                return true;
            }
            last = c == '>' ? last : c;
        }
    }
    return rest.size() > max_arguments;
}

/// A word the raw text has wherever a span names the definition: joining lines
/// and reading `::` and `#` as `.` never change a run of identifier characters.
struct Needle {
    std::string_view word; // "": no word tells, every text may name it
    bool last = false;     // the reference ends with `word`

    auto operator<=>(const Needle&) const = default;

    static Needle of(std::string_view name, std::string_view qualified) {
        const auto tail = last_word(name);
        if (!tail.empty() && tail == last_word(qualified)) {
            return {tail, true};
        }
        const auto word = longest_word(name);
        return {qualified.find(word) == std::string_view::npos ? std::string_view() : word, false};
    }

    bool in(std::string_view text) const {
        if (!last) {
            return text.find(word) != std::string_view::npos;
        }
        for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at)) {
            const bool starts = at == 0 || !word_char(text[at - 1]);
            at += word.size();
            if (starts && can_close(text.substr(at))) {
                return true;
            }
        }
        return false;
    }
};

/// A definition the docs may name, and the mentions found so far.
struct Wanted {
    Wanted(std::string_view symbol, std::string_view qualified_name)
        : name(symbol), qualified(normalized(qualified_name)), needle(Needle::of(name, qualified)) {
    }

    /// `span` is normalized.
    bool named_by(std::string_view span) const {
        return span == name || span == qualified ||
               (span.size() > qualified.size() && span.ends_with(qualified) &&
                span[span.size() - qualified.size() - 1] == '.');
    }

    std::string_view name;
    std::string qualified;
    Needle needle;
    std::vector<DocMention> found;
};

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

/// Whether a text with a backtick can hold a span the caller wants.
using Holds = std::function<bool(std::string_view text)>;

bool worth_parsing(std::string_view text, const Holds& holds) {
    return text.find('`') != std::string_view::npos && (!holds || holds(text));
}

/// Parse the inline grammar over the block's prose, omitting the blockquote
/// and list continuation markers supplied by the block grammar.
void inline_spans(std::string_view source, TSNode block, const std::string& section,
                  const Holds& holds, DocScan& scan, std::vector<CodeSpan>& out) {
    std::string prose;
    auto at = ts_node_start_byte(block);
    for (std::uint32_t i = 0; i < ts_node_named_child_count(block); ++i) {
        const auto marker = ts_node_named_child(block, i);
        prose += source.substr(at, ts_node_start_byte(marker) - at);
        at = ts_node_end_byte(marker);
    }
    prose += source.substr(at, ts_node_end_byte(block) - at);
    if (!worth_parsing(prose, holds)) {
        return;
    }
    ++scan.blocks;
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

/// The code spans of every block `holds` accepts (no `holds`: every block).
std::vector<CodeSpan> scan_spans(std::string_view markdown, const Holds& holds, DocScan& scan) {
    if (!worth_parsing(markdown, holds)) {
        return {};
    }
    // Blocks come from the Markdown grammar (fences in lists and quotes, HTML
    // blocks, indented code); code spans come from the inline grammar.
    static const analysis::parse::Language* const lang =
        analysis::parse::LanguageRegistry::builtin().find("markdown");
    if (lang == nullptr) {
        throw core::InvariantError("indexer::code_spans", "no markdown grammar is registered",
                                   "build with the official markdown plugin");
    }
    ++scan.files;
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
            inline_spans(markdown, node, section, holds, scan, out);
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

/// Gives `visit` each indexed Markdown file that is still on disk, in index order,
/// until it returns false. False when `expired` stopped the walk before a file.
bool each_doc(const IndexSnapshot& snap, const std::filesystem::path& root,
              const std::function<bool()>& expired,
              const std::function<bool(const std::string& path, std::string_view text)>& visit) {
    for (const auto& rec : snap.files()) {
        if (!rec->extracted || rec->extracted->facts().language != "markdown") {
            continue;
        }
        if (expired && expired()) {
            return false;
        }
        const auto text = workspace::read_text_if_exists(root / rec->path);
        if (text && !visit(rec->path, *text)) {
            return true;
        }
    }
    return true;
}

} // namespace

std::vector<CodeSpan> code_spans(std::string_view markdown) {
    DocScan scan;
    return scan_spans(markdown, {}, scan);
}

DocSpans load_doc_spans(const IndexSnapshot& snap, const std::filesystem::path& root,
                        const std::function<bool()>& expired) {
    DocSpans out;
    out.complete =
        each_doc(snap, root, expired, [&](const std::string& path, std::string_view text) {
            out.files.emplace_back(path, scan_spans(text, {}, out.scan));
            return true;
        });
    return out;
}

DocMentions doc_mentions(const IndexSnapshot& snap, const std::filesystem::path& root,
                         std::span<const analysis::index::Row> rows, std::size_t limit,
                         const std::function<bool()>& expired) {
    DocMentions out;
    std::vector<Wanted> wanted;
    for (const auto row : rows) {
        wanted.emplace_back(snap.symbols().name(row), snap.symbols().qualified_name(row));
    }
    std::set<Needle> needles; // of the rows still short of `limit`
    const auto more_wanted = [&] {
        needles.clear();
        for (const auto& w : wanted) {
            if (w.found.size() < limit) {
                needles.insert(w.needle);
            }
        }
        return !needles.empty();
    };
    const auto holds = [&](std::string_view text) {
        return std::any_of(needles.begin(), needles.end(),
                           [&](const Needle& needle) { return needle.in(text); });
    };
    const auto visit = [&](const std::string& path, std::string_view text) {
        for (const auto& span : scan_spans(text, holds, out.scan)) {
            const std::string s = normalized(span.text);
            for (auto& w : wanted) {
                if (w.found.size() < limit && w.named_by(s)) {
                    w.found.push_back({path, span.line, span.section});
                }
            }
        }
        return more_wanted();
    };
    out.complete = !more_wanted() || each_doc(snap, root, expired, visit);
    for (auto& w : wanted) {
        out.rows.push_back(std::move(w.found));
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
