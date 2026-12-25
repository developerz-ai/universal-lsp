#include "analysis/extract/doc_text.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>

namespace ulsp::analysis::extract {
namespace {

std::string_view trimmed(std::string_view line) {
    const auto first = line.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return {};
    }
    return line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
}

struct Block {
    std::string_view open;
    std::string_view close;
};

/// The longest that opens first: `/**` before `/*`.
constexpr Block kBlocks[]{
    {"\"\"\"", "\"\"\""}, {"'''", "'''"},  {"/*", "*/"},   {"(*", "*)"},
    {"{-", "-}"},         {"<!--", "-->"}, {"--[[", "]]"}, {"\"", "\""},
};

/// `///` of `/// Says so.`, `--` of `-- | Says so.`: the first line's punctuation.
std::string_view line_mark(std::string_view line) {
    return line.substr(0, std::min(line.find_first_not_of("/#-%;!"), line.size()));
}

/// The C# XML documentation vocabulary. A known name is what tells a tag from
/// a type argument in prose (`Vec<T>`) or a comparison (`a < b`).
constexpr std::string_view kTags[]{
    "c",    "code",    "example",     "exception",  "inheritdoc",   "list",
    "para", "param",   "paramref",    "permission", "remarks",      "returns",
    "see",  "seealso", "summary",     "typeparam",  "typeparamref", "value",
    "item", "term",    "description", "listheader",
};

bool is_doc_tag(std::string_view name) {
    return std::ranges::find(kTags, name) != std::end(kTags);
}

/// The end of the C# doc tag at `at`, or `npos` if this `<` is not one.
std::size_t tag_end(std::string_view text, std::size_t at) {
    if (at == std::string_view::npos || at + 1 >= text.size() || text[at] != '<') {
        return std::string_view::npos;
    }
    std::size_t i = at + 1;
    if (text[i] == '/') {
        ++i;
    }
    if (i >= text.size() || !std::isalpha(static_cast<unsigned char>(text[i]))) {
        return std::string_view::npos;
    }
    const auto start = i;
    while (i < text.size() && (std::isalnum(static_cast<unsigned char>(text[i])) != 0 ||
                               text[i] == ':' || text[i] == '-')) {
        ++i;
    }
    if (!is_doc_tag(text.substr(start, i - start))) {
        return std::string_view::npos;
    }
    if (i < text.size() && text[i] != '>' && text[i] != '/' &&
        !std::isspace(static_cast<unsigned char>(text[i]))) {
        return std::string_view::npos;
    }
    const auto close = text.find('>', i);
    if (close == std::string_view::npos || text.find('<', i) < close) {
        return std::string_view::npos;
    }
    char quote = 0;
    for (std::size_t j = i; j < close; ++j) {
        if (quote != 0) {
            if (text[j] == quote) {
                quote = 0;
            }
        } else if (std::string_view("\"'").find(text[j]) != std::string_view::npos) {
            quote = text[j];
        }
    }
    return quote == 0 ? close + 1 : std::string_view::npos;
}

/// The attributes of a tag whose values say something: `cref` of `<see cref="Store"/>`.
/// `type="bullet"` and `language="csharp"` are markup, not documentation.
constexpr std::string_view kValueAttributes[]{"cref", "name", "langword", "href"};

/// The values of those attributes: `Store` of `<see cref="Store"/>`.
std::string attribute_values(std::string_view tag) {
    std::string out;
    std::size_t at = 0;
    while (true) {
        const auto name_end = tag.find_first_of(" =\t", at);
        if (name_end == std::string_view::npos) {
            break;
        }
        const auto name = tag.substr(at, name_end - at);
        auto value_at = tag.find_first_not_of(" =\t", name_end);
        if (value_at == std::string_view::npos || (tag[value_at] != '"' && tag[value_at] != '\'')) {
            at = name_end + 1; // skip a valueless attribute, not the next one's quote
            continue;
        }
        at = value_at;
        const char quote = tag[at++];
        const auto end = tag.find(quote, at);
        if (end == std::string_view::npos) {
            break;
        }
        if (std::ranges::find(kValueAttributes, name) != std::end(kValueAttributes)) {
            if (!out.empty()) {
                out.push_back(' ');
            }
            out.append(tag.substr(at, end - at));
        }
        at = end + 1;
    }
    return out;
}

/// Add a word separator between an attribute value's word and what follows.
/// Whitespace and punctuation need none; another value, `(`, or a word does.
bool separates(const std::string& out, std::string_view after) {
    if (out.empty() || after.empty()) {
        return false;
    }
    const auto c = static_cast<unsigned char>(after.front());
    return std::isalnum(c) != 0 || c >= 0x80U || c == '<' || c == '(';
}

/// C# XML doc markup contributes its text, not its element and attribute names.
std::string without_xml_tags(std::string_view text) {
    std::string out;
    bool pending_space = false;
    while (!text.empty()) {
        auto at = text.find('<');
        auto end = tag_end(text, at);
        while (end == std::string_view::npos && at != std::string_view::npos) {
            at = text.find('<', at + 1);
            end = tag_end(text, at);
        }
        if (end == std::string_view::npos) {
            if (pending_space && separates(out, text)) {
                out.push_back(' ');
            }
            out.append(text);
            break;
        }
        const auto tag = text.substr(at + 1, end - at - 2);
        const auto before = text.substr(0, at);
        if (!before.empty()) {
            if (pending_space && separates(out, before)) {
                out.push_back(' ');
            }
            out.append(before);
            pending_space = false;
        }
        if (!tag.starts_with('/')) {
            const auto value = attribute_values(tag);
            if (!value.empty()) {
                if (pending_space && separates(out, value)) {
                    out.push_back(' ');
                }
                out.append(value);
                pending_space = true;
            }
        }
        text.remove_prefix(end);
    }
    for (std::size_t at = out.find("  "); at != std::string::npos; at = out.find("  ", at)) {
        out.erase(at, 1);
    }
    return out;
}

} // namespace

std::string doc_text(std::string_view raw, std::string_view language) {
    const bool xml = language == "csharp";
    raw = trimmed(raw.substr(std::min(raw.find_first_not_of(" \t\r\n"), raw.size())));
    const auto quote = raw.find_first_of("\"'");
    if (quote != std::string_view::npos && quote <= 2 &&
        std::ranges::all_of(raw.substr(0, quote), [](char c) {
            return c == '~' || std::isalpha(static_cast<unsigned char>(c)) != 0;
        })) {
        raw.remove_prefix(quote); // `r"""`, `~S"""`
    }
    const auto* const block =
        std::ranges::find_if(kBlocks, [&](const Block& b) { return raw.starts_with(b.open); });
    const bool is_block = block != std::end(kBlocks);
    if (is_block) {
        raw.remove_prefix(block->open.size());
        while (raw.ends_with('\n') || raw.ends_with(' ')) {
            raw.remove_suffix(1);
        }
        raw.remove_suffix(raw.ends_with(block->close) ? block->close.size() : 0);
        while (raw.starts_with('*') || raw.starts_with('!')) { // `/**`, `/*!`
            raw.remove_prefix(1);
        }
    }
    const auto mark = is_block ? std::string_view{} : line_mark(raw);
    std::string out;
    while (!raw.empty()) {
        const auto end = raw.find('\n');
        auto line = trimmed(raw.substr(0, end));
        raw.remove_prefix(end == std::string_view::npos ? raw.size() : end + 1);
        if (is_block && block->open == "/*") {                  // ` * says so`
            line.remove_prefix(line.starts_with("/*") ? 2 : 0); // a run of one-line comments
            line.remove_suffix(line.ends_with("*/") ? 2 : 0);
            line.remove_prefix(line.starts_with('*') ? 1 : 0);
        } else if (!mark.empty()) {
            line.remove_prefix(line.starts_with(mark)
                                   ? mark.size()
                                   : std::min(line_mark(line).size(), mark.size()));
        }
        line = trimmed(line);
        line.remove_prefix(line.starts_with("| ") && out.empty() ? 2 : 0); // Haskell's `-- | `
        if (!line.empty()) {
            const std::string said = xml ? without_xml_tags(line) : std::string(line);
            if (!said.empty()) {
                out.append(said).push_back('\n');
            }
        } else if (!out.empty()) {
            out.push_back('\n');
        }
    }
    while (!out.empty() && out.back() == '\n') {
        out.pop_back();
    }
    return out;
}

} // namespace ulsp::analysis::extract
