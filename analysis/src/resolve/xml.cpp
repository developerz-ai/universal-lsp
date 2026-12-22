#include "xml.hpp"

#include <algorithm>
#include <cstdint>

namespace ulsp::analysis::resolve {
namespace {

/// Deeper than any build file: a hostile one must not recurse the stack away.
constexpr int kMaxDepth = 64;

class Reader {
public:
    explicit Reader(std::string_view text) : text_(text) {}

    core::Result<XmlElement> document() {
        if (text_.starts_with("\xEF\xBB\xBF")) {
            at_ = 3;
        }
        if (!misc()) {
            return failure();
        }
        XmlElement root;
        if (!element(root, 0) || !misc() || at_ != text_.size()) {
            return failure();
        }
        return root;
    }

private:
    core::Failure<core::ConfigError> failure() const {
        return core::fail(core::ConfigError{
            "resolve::read_xml",
            "not XML this reader reads, at byte " + std::to_string(at_) +
                (why_.empty() ? std::string{} : ": " + why_),
            "fix the file; until then it is read as a project of unknown content"});
    }

    bool fail(std::string why) {
        if (why_.empty()) {
            why_ = std::move(why);
        }
        return false;
    }

    bool eat(std::string_view s) {
        if (text_.substr(at_).starts_with(s)) {
            at_ += s.size();
            return true;
        }
        return false;
    }

    void space() {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' ||
                                      text_[at_] == '\r' || text_[at_] == '\n')) {
            ++at_;
        }
    }

    bool skip_to(std::string_view end) {
        const auto found = text_.find(end, at_);
        if (found == std::string_view::npos) {
            return fail("no closing " + std::string(end));
        }
        at_ = found + end.size();
        return true;
    }

    /// Whitespace, comments and processing instructions outside the root.
    bool misc() {
        while (true) {
            space();
            if (eat("<!--")) {
                if (!skip_to("-->")) {
                    return false;
                }
            } else if (eat("<?")) {
                if (!skip_to("?>")) {
                    return false;
                }
            } else if (text_.substr(at_).starts_with("<!")) {
                return fail("a document type is not read");
            } else {
                return true;
            }
        }
    }

    static bool name_char(char c) {
        return c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '/' && c != '>' &&
               c != '=' && c != '<' && c != '"' && c != '\'' && c != '&';
    }

    std::string name() {
        const auto from = at_;
        while (at_ < text_.size() && name_char(text_[at_])) {
            ++at_;
        }
        return std::string(text_.substr(from, at_ - from));
    }

    static void utf8(std::string& out, std::uint32_t cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    /// At '&': appends what the entity stands for.
    bool entity(std::string& out) {
        const auto end = text_.find(';', at_);
        if (end == std::string_view::npos || end - at_ > 12) {
            return fail("an unterminated entity");
        }
        const auto ref = text_.substr(at_ + 1, end - at_ - 1);
        at_ = end + 1;
        static constexpr std::pair<std::string_view, char> kNamed[] = {
            {"lt", '<'}, {"gt", '>'}, {"amp", '&'}, {"quot", '"'}, {"apos", '\''}};
        for (const auto& [n, c] : kNamed) {
            if (ref == n) {
                out += c;
                return true;
            }
        }
        if (ref.size() < 2 || ref[0] != '#') {
            return fail("the entity &" + std::string(ref) + "; is not read");
        }
        const bool hex = ref[1] == 'x' || ref[1] == 'X';
        const auto digits = ref.substr(hex ? 2 : 1);
        std::uint32_t cp = 0;
        for (const char c : digits) {
            const int d = c >= '0' && c <= '9'          ? c - '0'
                          : hex && c >= 'a' && c <= 'f' ? c - 'a' + 10
                          : hex && c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                        : -1;
            if (d < 0) {
                return fail("a malformed character reference");
            }
            cp = cp * (hex ? 16 : 10) + static_cast<std::uint32_t>(d);
        }
        if (digits.empty() || cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            return fail("a character reference out of range");
        }
        utf8(out, cp);
        return true;
    }

    bool attribute(XmlElement& e) {
        auto key = name();
        if (key.empty()) {
            return fail("an attribute without a name");
        }
        space();
        if (!eat("=")) {
            return fail("an attribute without a value");
        }
        space();
        if (at_ >= text_.size() || (text_[at_] != '"' && text_[at_] != '\'')) {
            return fail("an unquoted attribute value");
        }
        const char quote = text_[at_++];
        std::string value;
        while (at_ < text_.size() && text_[at_] != quote) {
            if (text_[at_] == '&') {
                if (!entity(value)) {
                    return false;
                }
            } else if (text_[at_] == '<') {
                return fail("'<' in an attribute value");
            } else {
                value += text_[at_++];
            }
        }
        if (!eat(std::string_view(&quote, 1))) {
            return fail("an unterminated attribute value");
        }
        e.attrs.emplace_back(std::move(key), std::move(value));
        return true;
    }

    bool element(XmlElement& e, int depth) {
        if (depth > kMaxDepth) {
            return fail("nested deeper than " + std::to_string(kMaxDepth));
        }
        if (!eat("<")) {
            return fail("no element");
        }
        e.name = name();
        if (e.name.empty()) {
            return fail("an element without a name");
        }
        while (true) {
            const auto before = at_;
            space();
            if (eat("/>")) {
                return true;
            }
            if (eat(">")) {
                break;
            }
            if (at_ == before) {
                return fail("an attribute not separated by space");
            }
            if (!attribute(e)) {
                return false;
            }
        }
        while (at_ < text_.size()) {
            if (eat("</")) {
                if (name() != e.name) {
                    return fail("</...> does not close <" + e.name + ">");
                }
                space();
                return eat(">") || fail("an unterminated closing tag");
            }
            if (eat("<!--")) {
                if (!skip_to("-->")) {
                    return false;
                }
            } else if (eat("<![CDATA[")) {
                const auto end = text_.find("]]>", at_);
                if (end == std::string_view::npos) {
                    return fail("an unterminated CDATA section");
                }
                e.text.append(text_.substr(at_, end - at_));
                at_ = end + 3;
            } else if (eat("<?")) {
                if (!skip_to("?>")) {
                    return false;
                }
            } else if (text_[at_] == '<') {
                if (!element(e.children.emplace_back(), depth + 1)) {
                    return false;
                }
            } else if (text_[at_] == '&') {
                if (!entity(e.text)) {
                    return false;
                }
            } else {
                e.text += text_[at_++];
            }
        }
        return fail("<" + e.name + "> is never closed");
    }

    std::string_view text_;
    std::size_t at_ = 0;
    std::string why_;
};

} // namespace

bool same_name(std::string_view a, std::string_view b) noexcept {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
                                              [&](char x, char y) { return lower(x) == lower(y); });
}

std::string_view XmlElement::attr(std::string_view key) const {
    for (const auto& [k, v] : attrs) {
        if (same_name(k, key)) {
            return v;
        }
    }
    return {};
}

bool XmlElement::has_attr(std::string_view key) const {
    return std::ranges::any_of(attrs, [&](const auto& a) { return same_name(a.first, key); });
}

core::Result<XmlElement> read_xml(std::string_view text) {
    return Reader(text).document();
}

} // namespace ulsp::analysis::resolve
