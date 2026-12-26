#include "engine/index/doc_mentions.hpp"

#include "engine/index/queries.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <memory>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace ulsp::indexer {
namespace {

using analysis::extract::FileFacts;

/// The span as a code reference: `(args)` dropped, `::`, `#` and PHP's `\` read as `.`.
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
            out += span[i] == '#' || span[i] == '\\' ? '.' : span[i];
        }
    }
    return out;
}

bool word_char(char c) {
    const auto u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_' || u >= 0x80;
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

/// The multi-byte character `s` begins with, when a language can spell a name
/// with it: not punctuation, a symbol, an arrow or an emoji. Its length, or 0.
std::size_t name_character(std::string_view s) {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(s[i]); };
    const std::size_t size = byte(0) >= 0xF0 ? 4 : byte(0) >= 0xE0 ? 3 : 2;
    if (byte(0) < 0xC2 || s.size() < size) {
        return 0;
    }
    std::uint32_t c = byte(0) & (0xFFU >> (size + 1));
    for (std::size_t i = 1; i < size; ++i) {
        c = (c << 6U) | (byte(i) & 0x3FU);
    }
    const auto in = [c](std::uint32_t first, std::uint32_t last) {
        return c >= first && c <= last;
    };
    const bool other = (in(0x80, 0xBF) && c != 0xAA && c != 0xB5 && c != 0xBA) || c == 0xD7 ||
                       c == 0xF7 || in(0x2000, 0x2BFF) || in(0x2E00, 0x2E7F) ||
                       in(0x3000, 0x3004) || in(0x3008, 0x3020) || in(0xE000, 0xF8FF) ||
                       in(0xFE00, 0xFE6F) || in(0xFF00, 0xFF0F) || in(0x1F000, 0x1FAFF);
    return other ? 0 : size;
}

/// `s` (normalized) as a qualified name: identifiers joined by `.`, the last
/// one perhaps a Ruby method's (`empty?`, `save!`, `value=`).
bool identifier_path(std::string_view s) {
    if (s.ends_with('?') || s.ends_with('!') || s.ends_with('=')) {
        s.remove_suffix(1);
    }
    if (s.empty() || s.front() == '.' || s.back() == '.') {
        return false;
    }
    for (std::size_t i = 0; i < s.size();) {
        const char c = s[i];
        const bool ascii =
            std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '.' || c == '$';
        const auto size = ascii                                   ? std::size_t{1}
                          : static_cast<unsigned char>(c) >= 0x80 ? name_character(s.substr(i))
                                                                  : 0;
        if (size == 0) {
            return false;
        }
        i += size;
    }
    return true;
}

/// A definition the docs may name, and the mentions found so far.
struct Wanted {
    Wanted(std::string_view symbol, std::string_view qualified_name)
        : name(symbol), qualified(normalized(qualified_name)), word(longest_word(name)) {
        if (qualified.find(word) == std::string::npos) {
            word = {};
        }
    }

    /// `span` is normalized.
    bool named_by(std::string_view span) const {
        return span == name || span == qualified ||
               (span.size() > qualified.size() && span.ends_with(qualified) &&
                span[span.size() - qualified.size() - 1] == '.');
    }

    std::string_view name;
    std::string qualified;
    /// Stands in every span that names this, as written: reading `::` and `#`
    /// as `.` never changes a run of identifier characters. "": no word does.
    std::string_view word;
    std::vector<DocMention> found;
};

/// Gives `visit` each indexed Markdown file's facts, in index order, until it
/// returns false. False when `expired` stopped the walk before a file.
template <class Visit>
bool each_doc(const IndexSnapshot& snap, const std::function<bool()>& expired, Visit&& visit) {
    for (const auto& rec : snap.files()) {
        if (rec->language() != "markdown") {
            continue;
        }
        if (expired && expired()) {
            return false;
        }
        const auto facts = rec->extracted->full();
        if (!visit(rec->path, *facts)) {
            return true;
        }
    }
    return true;
}

} // namespace

DocMentions doc_mentions(const IndexSnapshot& snap, std::span<const analysis::index::Row> rows,
                         std::size_t limit, const std::function<bool()>& expired) {
    DocMentions out;
    std::vector<Wanted> wanted;
    for (const auto row : rows) {
        wanted.emplace_back(snap.symbols().name(row), snap.symbols().qualified_name(row));
    }
    const auto short_of_limit = [&](const Wanted& w) { return w.found.size() < limit; };
    // `Publish#call` is no mention of `Publish.call`, but where that is all there is.
    const auto means = [&](std::string_view span, analysis::index::Row row) {
        if (!other_side(snap, span, row)) {
            return true;
        }
        const auto meant =
            resolve_symbol(snap, span.ends_with(')') ? span.substr(0, span.find('(')) : span);
        return std::ranges::find(meant, row) != meant.end();
    };
    const auto visit = [&](const std::string& path, const FileFacts& facts) {
        const auto in_file = [&](std::string_view text) {
            return std::any_of(wanted.begin(), wanted.end(), [&](const Wanted& w) {
                return short_of_limit(w) && text.find(w.word) != std::string_view::npos;
            });
        };
        const auto& spans = *facts.code_spans;
        // Span texts stand whole in the string pool: one search skips most files.
        const std::size_t size = in_file(facts.strings) ? spans.size() : 0;
        for (std::size_t i = 0; i < size; ++i) {
            const auto text = facts.str(spans.text[i]);
            if (!in_file(text)) {
                continue;
            }
            const std::string s = normalized(text);
            for (std::size_t of = 0; of < wanted.size(); ++of) {
                auto& w = wanted[of];
                if (short_of_limit(w) && w.named_by(s) && means(text, rows[of])) {
                    w.found.push_back(
                        {path, spans.line[i] + 1, std::string(facts.str(spans.section[i]))});
                }
            }
        }
        return std::any_of(wanted.begin(), wanted.end(), short_of_limit);
    };
    out.complete = std::none_of(wanted.begin(), wanted.end(), short_of_limit) ||
                   each_doc(snap, expired, visit);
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

DocDrifts doc_drift(const IndexSnapshot& snap, const std::function<bool()>& expired) {
    std::unordered_set<std::string_view> file_names; // `README.md` is a file, not `md` of README
    for (const auto& rec : snap.files()) {
        const std::string_view path = rec->path;
        file_names.insert(path.substr(path.rfind('/') + 1));
    }
    // `plan.md` is a file, indexed or not; `Reply.json()` is a call.
    const auto names_a_file = [&](const std::string& s) {
        return file_names.contains(s) || s.ends_with(".txt") ||
               snap.languages().detect(s, {}) != nullptr;
    };
    const auto stale = [&](const std::string& s, bool call) {
        if (!identifier_path(s) || (!call && names_a_file(s))) {
            return false;
        }
        const auto dot = s.find('.');
        if (dot == std::string::npos || snap.exact(s.substr(0, dot)).empty() ||
            !resolve_symbol(snap, s).empty()) {
            return false;
        }
        // `Config.path?` may ask about, or declare optional, a `path` that exists;
        // `Config.path?()` calls a method of that very name.
        const bool suffixed = !call && (s.ends_with('?') || s.ends_with('!') || s.ends_with('='));
        return !suffixed || resolve_symbol(snap, s.substr(0, s.size() - 1)).empty();
    };
    DocDrifts out;
    // Docs repeat the names they use: the answers for the bare ones, and the calls.
    std::array<std::unordered_map<std::string, bool>, 2> known;
    out.complete = each_doc(snap, expired, [&](const std::string& path, const FileFacts& facts) {
        const auto& spans = *facts.code_spans;
        for (std::size_t i = 0; i < spans.size(); ++i) {
            const auto text = facts.str(spans.text[i]);
            const bool call = text.ends_with(')');
            const auto [it, fresh] = known.at(call ? 1 : 0).try_emplace(normalized(text), false);
            if (fresh) {
                it->second = stale(it->first, call);
            }
            if (it->second) {
                out.found.push_back({path, spans.line[i] + 1, std::string(text)});
            }
        }
        return true;
    });
    std::sort(out.found.begin(), out.found.end(), [](const DocDrift& a, const DocDrift& b) {
        return std::tie(a.path, a.line, a.span) < std::tie(b.path, b.line, b.span);
    });
    return out;
}

} // namespace ulsp::indexer
