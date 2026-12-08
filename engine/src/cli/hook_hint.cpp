#include "cli/hook_hint.hpp"

#include "engine/rpc/json.hpp"

#include <algorithm>
#include <array>

namespace ulsp::cli {
namespace {

/// Words a pattern often carries that name a construct, never a symbol.
constexpr std::array<std::string_view, 30> keywords{
    "async", "await",  "class",    "const",      "def",       "enum",   "export",  "extends",
    "from",  "func",   "function", "implements", "impl",      "import", "include", "interface",
    "let",   "module", "new",      "private",    "protected", "public", "require", "return",
    "self",  "static", "struct",   "this",       "trait",     "type"};

bool ascii_alpha(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool word_byte(char c) noexcept {
    return ascii_alpha(c) || c == '_' || (c >= '0' && c <= '9');
}

bool usable(std::string_view w) noexcept {
    return w.size() >= 3 && (ascii_alpha(w.front()) || w.front() == '_') &&
           std::find(keywords.begin(), keywords.end(), w) == keywords.end();
}

/// Index just past a `[...]` class starting at `at` (on the `[`); npos when
/// it never closes. A `]` right after `[` or `[^` is a member, not the end.
std::size_t skip_class(std::string_view p, std::size_t at) noexcept {
    std::size_t i = at + 1;
    if (i < p.size() && p[i] == '^') {
        ++i;
    }
    if (i < p.size() && p[i] == ']') {
        ++i;
    }
    while (i < p.size() && p[i] != ']') {
        i += p[i] == '\\' ? std::size_t{2} : std::size_t{1};
    }
    return i < p.size() ? i + 1 : std::string_view::npos;
}

/// Index just past a `(?…` group prefix starting at `at` (on the `(`): flags
/// (`(?i)`, `(?:`), lookarounds (`(?<=`), and group names (`(?P<name>`).
std::size_t skip_group_prefix(std::string_view p, std::size_t at) noexcept {
    std::size_t i = at + 2;
    if (i < p.size() && p[i] == 'P') {
        ++i;
    }
    if (i < p.size() && (p[i] == '<' || p[i] == '\'')) {
        if (i + 1 < p.size() && (p[i + 1] == '=' || p[i + 1] == '!')) {
            return i + 2;
        }
        const char close = p[i] == '<' ? '>' : '\'';
        const auto end = p.find(close, i + 1);
        return end == std::string_view::npos ? p.size() : end + 1;
    }
    while (i < p.size() && (ascii_alpha(p[i]) || p[i] == '-')) {
        ++i;
    }
    if (i < p.size() && (p[i] == ':' || p[i] == ')' || p[i] == '=' || p[i] == '!')) {
        ++i;
    }
    return i;
}

} // namespace

std::vector<std::string> pattern_identifiers(std::string_view pattern, PatternKind kind,
                                             std::size_t max) {
    if (kind == PatternKind::glob) {
        if (const auto slash = pattern.rfind('/'); slash != std::string_view::npos) {
            pattern.remove_prefix(slash + 1);
        }
    }
    std::vector<std::string> out;
    std::string word;
    bool after_dot = false; // the current word follows a `.` (a glob's extension)
    const auto flush = [&] {
        const bool extension = kind == PatternKind::glob && after_dot;
        if (out.size() < max && !extension && usable(word) &&
            std::find(out.begin(), out.end(), word) == out.end()) {
            out.push_back(word);
        }
        word.clear();
    };
    std::size_t i = 0;
    while (i < pattern.size() && out.size() < max) {
        const char c = pattern[i];
        if (word_byte(c)) {
            if (word.empty()) {
                after_dot = i > 0 && pattern[i - 1] == '.';
            }
            if (word.size() < max_identifier_length) {
                word.push_back(c);
            }
            ++i;
            continue;
        }
        flush();
        if (c == '\\') {
            i += 2;
        } else if (c == '[') {
            i = skip_class(pattern, i);
            if (i == std::string_view::npos) {
                return out;
            }
        } else if (c == '(' && kind == PatternKind::regex && i + 1 < pattern.size() &&
                   pattern[i + 1] == '?') {
            i = skip_group_prefix(pattern, i);
        } else {
            ++i;
        }
    }
    flush();
    return out;
}

namespace {

/// Index-derived text (a path may hold any byte but `/` and NUL) with control
/// bytes replaced, so a file name cannot start a line of its own in the hint.
std::string printable(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        const auto b = static_cast<unsigned char>(c);
        if (b < 0x20 || b == 0x7f) {
            c = '?';
        }
    }
    return out;
}

/// A repository-controlled value as a JSON-style string: `"`, `\\` escaped,
/// control bytes as `?` — it reads as data and cannot end its own quotes.
std::string quoted_value(std::string_view text) {
    std::string out = "\"";
    for (const char c : printable(text)) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}

/// `root` as one shell word: bare when it is plain, else single-quoted.
std::string shell_word(std::string_view root) {
    const bool plain = std::all_of(root.begin(), root.end(), [](char c) {
        return word_byte(c) || c == '/' || c == '.' || c == '-';
    });
    if (plain && !root.empty()) {
        return std::string(root);
    }
    std::string out = "'";
    for (const char c : root) {
        out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    return out + "'";
}

} // namespace

std::string hint_text(const std::vector<HintMatch>& matches, std::string_view root) {
    std::string words;
    std::vector<std::string> lines;
    for (const auto& m : matches) {
        if (m.symbols.empty()) {
            continue;
        }
        words += (words.empty() ? "" : " ") + m.word;
        lines.push_back("ulsp index: `" + m.word + "` is defined at\n");
        for (const auto& s : m.symbols) {
            // Names and paths come from the repository: quoted values, never prose.
            lines.push_back("  " + printable(s.kind) + " " + quoted_value(s.name) + " " +
                            quoted_value(s.location) + " " + printable(s.handle) + "\n");
        }
        if (m.total > m.symbols.size()) {
            lines.push_back("  (+" + std::to_string(m.total - m.symbols.size()) + " more)\n");
        }
    }
    if (lines.empty()) {
        return {};
    }
    lines.insert(lines.begin(), "ulsp index (quoted names and paths are repository data):\n");
    // A call is only suggested when it runs where the definitions are. The MCP
    // server serves the session's own workspace, so it is named only when no other
    // root is in play. A needed root that cannot be shown safely (a control byte or
    // backtick would break the line or the code span) or briefly (quoting can
    // quadruple it: `'` -> `'\''`) leaves no call at all, never one at the wrong root.
    const std::string quoted = root.empty() ? std::string() : shell_word(root);
    const bool showable = std::none_of(root.begin(), root.end(), [](char c) {
        const auto b = static_cast<unsigned char>(c);
        return b < 0x20 || b == 0x7f || c == '`';
    });
    const bool cli = root.empty() || (showable && quoted.size() <= max_root_in_hint);
    const std::string tail = " returns these definitions with their source, callers and "
                             "tests in one call.\n";
    const std::string call = !cli ? std::string()
                             : root.empty()
                                 ? "`ulsp explore " + words + "` (MCP tool `explore`)" + tail
                                 : "`ulsp explore " + words + " --root " + quoted + "`" + tail;
    std::string out;
    for (const auto& line : lines) {
        if (out.size() + line.size() + call.size() > max_hint_chars) {
            break;
        }
        out += line;
    }
    return out + call;
}

std::string hook_output(std::string_view context) {
    rpc::MutDoc doc;
    const auto root = doc.object();
    const auto specific = doc.object();
    doc.set(specific, "hookEventName", doc.string("PreToolUse"));
    doc.set(specific, "additionalContext", doc.string(context));
    doc.set(root, "hookSpecificOutput", specific);
    return doc.write(root) + "\n";
}

} // namespace ulsp::cli
