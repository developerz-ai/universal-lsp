#include "engine/index/doc_mentions.hpp"

#include "engine/index/queries.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <tuple>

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

std::size_t indent_of(std::string_view line) {
    std::size_t n = 0;
    for (const char c : line) {
        if (c == ' ') {
            ++n;
        } else if (c == '\t') {
            n += 4;
        } else {
            break;
        }
    }
    return n;
}

/// A fence opener/closer: up to 3 spaces, then 3+ of ` or ~. A backtick
/// fence's info string may not hold a backtick (CommonMark): "```a```" on its
/// own is an inline span, not a fence.
std::size_t fence(std::string_view line, char& marker) {
    if (indent_of(line) > 3) {
        return 0;
    }
    line = trim(line);
    if (line.empty() || (line.front() != '`' && line.front() != '~')) {
        return 0;
    }
    const char c = line.front();
    std::size_t n = 0;
    while (n < line.size() && line[n] == c) {
        ++n;
    }
    if (n < 3 || (c == '`' && line.substr(n).find('`') != std::string_view::npos)) {
        return 0;
    }
    marker = c;
    return n;
}

void spans_of_line(std::string_view line, std::uint32_t number, const std::string& section,
                   std::vector<CodeSpan>& out) {
    std::size_t i = 0;
    while (i < line.size()) {
        if (line[i] != '`') {
            ++i;
            continue;
        }
        std::size_t run = 0;
        while (i + run < line.size() && line[i + run] == '`') {
            ++run;
        }
        const std::size_t start = i + run;
        std::size_t j = start;
        bool closed = false;
        while (j < line.size()) {
            if (line[j] != '`') {
                ++j;
                continue;
            }
            std::size_t close = 0;
            while (j + close < line.size() && line[j + close] == '`') {
                ++close;
            }
            if (close == run) {
                const std::string_view text = trim(line.substr(start, j - start));
                if (!text.empty()) {
                    out.push_back({number, std::string(text), section});
                }
                i = j + close;
                closed = true;
                break;
            }
            j += close;
        }
        if (!closed) {
            i = start; // an unmatched run is literal backticks
        }
    }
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

/// Blockquote markers (`> `, nested) removed: a quoted fence is still a fence.
/// `depth` is how many were removed.
std::string_view unquote(std::string_view line, std::size_t& depth) {
    depth = 0;
    while (true) {
        const std::size_t indent = indent_of(line);
        if (indent > 3 || indent >= line.size() || line[indent] != '>') {
            return line;
        }
        ++depth;
        line.remove_prefix(indent + 1);
        if (!line.empty() && line.front() == ' ') {
            line.remove_prefix(1);
        }
    }
}

} // namespace

std::vector<CodeSpan> code_spans(std::string_view markdown) {
    std::vector<CodeSpan> out;
    std::string section;
    std::uint32_t number = 0;
    char open_marker = 0;
    std::size_t open_length = 0;
    std::size_t open_depth = 0; // blockquote depth the open fence lives in
    bool blank_before = true;
    bool indented_code = false;
    while (!markdown.empty()) {
        const auto nl = markdown.find('\n');
        std::string_view line = markdown.substr(0, nl);
        markdown = nl == std::string_view::npos ? std::string_view{} : markdown.substr(nl + 1);
        ++number;
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        std::size_t depth = 0;
        line = unquote(line, depth);
        if (open_length != 0 && depth < open_depth) {
            open_length = 0; // the blockquote ended, and an unclosed fence with it
        }
        char marker = 0;
        const std::size_t length = fence(line, marker);
        if (open_length != 0) {
            if (length >= open_length && marker == open_marker &&
                trim(line).find_first_not_of(marker) == std::string_view::npos) {
                open_length = 0;
            }
            continue;
        }
        if (length != 0) {
            open_marker = marker;
            open_length = length;
            open_depth = depth;
            continue;
        }
        const bool blank = trim(line).empty();
        indented_code = !blank && indent_of(line) >= 4 && (blank_before || indented_code);
        blank_before = blank;
        if (blank || indented_code) {
            continue;
        }
        const std::string_view text = trim(line);
        if (text.starts_with('#')) {
            std::size_t level = 0;
            while (level < text.size() && text[level] == '#') {
                ++level;
            }
            if (level <= 6 && (level == text.size() || text[level] == ' ')) {
                std::string_view title = trim(text.substr(level));
                while (title.ends_with('#')) {
                    title.remove_suffix(1);
                }
                section = std::string(text.substr(0, level)) + " " + std::string(trim(title));
            }
        }
        spans_of_line(line, number, section, out);
    }
    return out;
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
