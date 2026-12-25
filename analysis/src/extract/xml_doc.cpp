#include "xml_doc.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <iterator>
#include <optional>
#include <unordered_set>
#include <utility>

namespace ulsp::analysis::extract {
namespace {

constexpr std::string_view kSpace = " \t\r\n";
constexpr std::string_view kCdataOpen = "<![CDATA[";
constexpr std::string_view kCdataClose = "]]>";

bool is_name_char(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-' || c == '.' ||
           c == ':';
}

/// `<name a="b">`, `</name>` or `<name/>` at the start of a text.
struct Tag {
    std::string_view name;
    std::string_view attributes;
    std::size_t size = 0; ///< of the whole tag
    bool closes = false;  ///< `</name>`
    bool empty = false;   ///< `<name/>`
};

/// The value of the attribute `name`, empty when there is none.
std::string_view attribute(std::string_view attributes, std::string_view name) {
    while (true) {
        const auto equals = attributes.find('=');
        const auto open = attributes.find_first_of("\"'", equals);
        if (equals == std::string_view::npos || open == std::string_view::npos) {
            return {};
        }
        const auto close = attributes.find(attributes[open], open + 1);
        if (close == std::string_view::npos) {
            return {};
        }
        auto key = attributes.substr(0, equals);
        key.remove_prefix(std::min(key.find_first_not_of(kSpace), key.size()));
        key = key.substr(0, key.find_first_of(kSpace));
        if (key == name) {
            return attributes.substr(open + 1, close - open - 1);
        }
        attributes.remove_prefix(close + 1);
    }
}

/// The tag `text` starts with; nullopt when its `<` opens none, or its end is not there.
std::optional<Tag> tag_at(std::string_view text) {
    Tag tag;
    std::size_t at = 1;
    tag.closes = text.substr(at).starts_with('/');
    at += tag.closes ? 1 : 0;
    const auto name = at;
    while (at < text.size() && is_name_char(text[at])) {
        ++at;
    }
    tag.name = text.substr(name, at - name);
    if (tag.name.empty() || std::isalpha(static_cast<unsigned char>(tag.name.front())) == 0) {
        return std::nullopt;
    }
    const auto attributes = at;
    for (char quote = 0; at < text.size(); ++at) {
        const char c = text[at];
        if (quote != 0) {
            quote = c == quote ? '\0' : quote;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '<') {
            return std::nullopt; // `a <b and <c>`
        } else if (c == '>') {
            tag.attributes = text.substr(attributes, at - attributes);
            tag.empty = tag.attributes.ends_with('/');
            tag.size = at + 1;
            return tag;
        }
    }
    return std::nullopt;
}

/// What a tag names: `Store` of `cref="T:Store"`. A `type="bullet"` is markup, not a name.
std::string_view named_by(const Tag& tag) {
    for (const std::string_view key : {"cref", "name", "langword", "href"}) {
        auto value = attribute(tag.attributes, key);
        if (value.empty()) {
            continue;
        }
        const bool is_id = key == "cref" && value.size() > 2 && value[1] == ':' &&
                           std::isupper(static_cast<unsigned char>(value[0])) != 0;
        value.remove_prefix(is_id ? 2 : 0); // `T:`, `M:`: the kind the compiler writes
        return value;
    }
    return {};
}

/// The names that `</name>` closes somewhere: `<T>` in prose is none of them.
std::unordered_set<std::string_view> closed_names(std::string_view text) {
    std::unordered_set<std::string_view> out;
    for (auto at = text.find("</"); at != std::string_view::npos; at = text.find("</", at + 2)) {
        auto end = at + 2;
        while (end < text.size() && is_name_char(text[end])) {
            ++end;
        }
        out.insert(text.substr(at + 2, end - at - 2));
    }
    return out;
}

/// The first character of `text`, and how much of it says so: `<` and 4 for `&lt;`.
std::pair<char, std::size_t> escaped(std::string_view text) {
    constexpr std::pair<std::string_view, char> kEntities[]{
        {"&lt;", '<'}, {"&gt;", '>'}, {"&amp;", '&'}, {"&quot;", '"'}, {"&apos;", '\''}};
    for (const auto& [entity, c] : kEntities) {
        if (text.starts_with(entity)) {
            return {c, entity.size()};
        }
    }
    return {text.front(), 1};
}

/// Text put together with the space between its words said once: a blank, a new line where the
/// comment or an element begins one, an empty line between paragraphs.
class Prose {
public:
    void add(char c) {
        if (kSpace.find(c) != std::string_view::npos) {
            gap_ = true;
            written_ += c == '\n' ? 1 : 0;
            return;
        }
        const auto lines = std::min(std::max(written_, asked_), kParagraph);
        if (!out_.empty() && lines != 0) {
            out_.append(lines, '\n');
        } else if (!out_.empty() && gap_) {
            out_.push_back(' ');
        }
        gap_ = false;
        written_ = asked_ = 0;
        out_.push_back(c);
    }

    void add(std::string_view text) {
        for (const char c : text) {
            add(c);
        }
    }

    /// What comes next stands at least so many lines further down.
    void break_line(std::size_t lines) { asked_ = std::max(asked_, lines); }

    std::string take() && { return std::move(out_); }

    static constexpr std::size_t kParagraph = 2;

private:
    std::string out_;
    std::size_t written_ = 0; ///< new lines of the comment since the last word
    std::size_t asked_ = 0;   ///< by elements
    bool gap_ = false;
};

template <std::size_t N>
bool is_one_of(const std::string_view (&names)[N], std::string_view name) {
    return std::ranges::find(names, name) != std::end(names);
}

/// The elements of the top level that say something without an attribute, and with one.
constexpr std::string_view kPlain[]{"summary", "remarks", "inheritdoc",
                                    "returns", "value",   "example"};
constexpr std::string_view kNaming[]{"param",      "typeparam", "exception",
                                     "permission", "seealso",   "include"};
/// The elements that stand in a sentence and name something: with one of them a comment is XML
/// too, though it has no `<summary>`.
constexpr std::string_view kInline[]{"<see ", "<paramref ", "<typeparamref "};
/// The elements inside of a paragraph that begin a line.
constexpr std::string_view kBlocks[]{"para", "br",   "list",        "item",
                                     "term", "code", "description", "listheader"};

} // namespace

bool is_xml_doc(std::string_view text) {
    text.remove_prefix(std::min(text.find_first_not_of(kSpace), text.size()));
    for (const auto open : kInline) {
        const auto at = text.find(open);
        const auto tag = at == std::string_view::npos ? std::nullopt : tag_at(text.substr(at));
        if (tag && tag->attributes.find('=') != std::string_view::npos) {
            return true;
        }
    }
    const auto tag = text.starts_with('<') ? tag_at(text) : std::nullopt;
    if (!tag || tag->closes) {
        return false;
    }
    if (is_one_of(kNaming, tag->name)) {
        return tag->attributes.find('=') != std::string_view::npos; // `<param>` is a placeholder
    }
    // So is `<value>`, but where it is closed. A long summary may be cut before its end.
    return is_one_of(kPlain, tag->name) &&
           (tag->empty || tag->name == "summary" || tag->name == "remarks" ||
            text.find("</" + std::string(tag->name) + ">") != std::string_view::npos);
}

std::string xml_doc_text(std::string_view text) {
    const auto closed = closed_names(text);
    const auto is_markup = [&](const Tag& tag) {
        return tag.closes || tag.empty || closed.contains(tag.name) ||
               is_one_of(kPlain, tag.name) || is_one_of(kNaming, tag.name);
    };
    Prose out;
    std::size_t depth = 0;
    bool cdata_ends = true; // until one does not: then no later one does
    while (!text.empty()) {
        if (cdata_ends && text.starts_with(kCdataOpen)) {
            const auto end = text.find(kCdataClose);
            cdata_ends = end != std::string_view::npos;
            if (cdata_ends) {
                out.add(text.substr(kCdataOpen.size(), end - kCdataOpen.size()));
                text.remove_prefix(end + kCdataClose.size());
                continue;
            }
        }
        const auto tag = text.starts_with('<') ? tag_at(text) : std::nullopt;
        if (!tag || !is_markup(*tag)) {
            const auto [c, size] = escaped(text);
            out.add(c);
            text.remove_prefix(size);
            continue;
        }
        const bool is_top = depth <= (tag->closes ? 1U : 0U) &&
                            (is_one_of(kPlain, tag->name) || is_one_of(kNaming, tag->name));
        if (is_top) {
            out.break_line(Prose::kParagraph);
        } else if (is_one_of(kBlocks, tag->name)) {
            out.break_line(1);
        }
        if (tag->empty) {
            out.add(named_by(*tag));
            out.break_line(is_top ? Prose::kParagraph : 0);
        } else if (tag->closes) {
            depth -= std::min(depth, std::size_t{1});
        } else {
            if (const auto name = named_by(*tag); is_top && !name.empty()) {
                out.add(name);
                out.add(": ");
            }
            ++depth;
        }
        text.remove_prefix(tag->size);
    }
    return std::move(out).take();
}

} // namespace ulsp::analysis::extract
