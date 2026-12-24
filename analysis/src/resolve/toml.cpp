#include "toml.hpp"

#include <algorithm>
#include <charconv>
#include <iterator>
#include <optional>
#include <system_error>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using Kind = TomlValue::Kind;

/// Deeper than any build file: a hostile one must not recurse the stack away.
constexpr std::size_t kMaxDepth = 64;
/// Of one table: each new key is looked for among them. web-sys has 1 700 features.
constexpr std::size_t kMaxKeys = 8192;

bool bare(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-';
}

void append_utf8(std::string& out, std::uint32_t cp) {
    const auto put = [&](std::uint32_t byte) { out += static_cast<char>(byte); };
    if (cp < 0x80U) {
        put(cp);
        return;
    }
    if (cp < 0x800U) {
        put(0xC0U | (cp >> 6U));
    } else {
        if (cp < 0x10000U) {
            put(0xE0U | (cp >> 12U));
        } else {
            put(0xF0U | (cp >> 18U));
            put(0x80U | ((cp >> 12U) & 0x3FU));
        }
        put(0x80U | ((cp >> 6U) & 0x3FU));
    }
    put(0x80U | (cp & 0x3FU));
}

class Reader {
public:
    explicit Reader(std::string_view text) : text_(text) {}

    core::Result<TomlValue> document() {
        eat("\xEF\xBB\xBF");
        TomlValue root;
        TomlValue* table = &root;
        for (blank_lines(); at_ < text_.size(); blank_lines()) {
            const bool read = peek() == '[' ? header(root, table) : pair(*table);
            if (!read || !line_end()) {
                return core::fail(core::ConfigError{
                    "resolve::read_toml",
                    "not TOML, at line " +
                        std::to_string(1 +
                                       std::count(text_.begin(),
                                                  text_.begin() + static_cast<std::ptrdiff_t>(at_),
                                                  '\n')) +
                        (why_.empty() ? std::string{} : ": " + why_),
                    "fix the file; until then it is read as a manifest of unknown content"});
            }
        }
        return root;
    }

private:
    bool fail(std::string why) {
        if (why_.empty()) {
            why_ = std::move(why);
        }
        return false;
    }

    char peek() const { return at_ < text_.size() ? text_[at_] : '\0'; }

    bool eat(std::string_view s) {
        if (!text_.substr(at_).starts_with(s)) {
            return false;
        }
        at_ += s.size();
        return true;
    }

    void space() {
        while (peek() == ' ' || peek() == '\t') {
            ++at_;
        }
    }

    void comment() {
        if (peek() == '#') {
            at_ = std::min(text_.find('\n', at_), text_.size());
        }
    }

    bool newline() { return eat("\n") || eat("\r\n"); }

    /// Spaces, comments and line ends: between statements, and in an array.
    void blank_lines() {
        do {
            space();
            comment();
        } while (newline());
    }

    bool line_end() {
        space();
        comment();
        return newline() || at_ == text_.size() || fail("text after a value");
    }

    /// `a."b c".d`
    std::optional<std::vector<std::string>> path() {
        std::vector<std::string> out;
        do {
            space();
            std::string key;
            if (peek() == '"' || peek() == '\'') {
                if (!quoted(key, false)) {
                    return std::nullopt;
                }
            } else {
                while (bare(peek())) {
                    key += text_[at_++];
                }
                if (key.empty()) {
                    fail("no key");
                    return std::nullopt;
                }
            }
            out.push_back(std::move(key));
            space();
        } while (out.size() < kMaxDepth && eat("."));
        return out;
    }

    bool takes_a_key(const TomlValue& table) {
        return table.keys.size() < kMaxKeys || fail("too many keys in one table");
    }

    /// The table `key` of `in`, made when it is not there; an array of tables is its
    /// last element. Null when `key` is something else, or one too many.
    TomlValue* open(TomlValue& in, const std::string& key) {
        const auto found = std::ranges::find(in.keys, key);
        if (found == in.keys.end()) {
            if (!takes_a_key(in)) {
                return nullptr;
            }
            in.keys.push_back(key);
            return &in.items.emplace_back();
        }
        auto& value = in.items[static_cast<std::size_t>(found - in.keys.begin())];
        if (value.kind == Kind::table) {
            return &value;
        }
        const bool tables = value.kind == Kind::array && !value.items.empty() &&
                            value.items.back().kind == Kind::table;
        return tables ? &value.items.back() : nullptr;
    }

    /// The table that holds the last key of `path`.
    TomlValue* holder(TomlValue& in, const std::vector<std::string>& path) {
        auto* table = &in;
        for (std::size_t i = 0; i + 1 < path.size() && table != nullptr; ++i) {
            table = open(*table, path[i]);
        }
        return table;
    }

    /// `[a.b]`, `[[a.b]]`: what follows belongs to `table`.
    bool header(TomlValue& root, TomlValue*& table) {
        const bool element = eat("[[");
        if (!element) {
            eat("[");
        }
        const auto keys = path();
        if (!keys || !eat(element ? "]]" : "]")) {
            return fail("no closing bracket of a table's name");
        }
        auto* const in = holder(root, *keys);
        if (in == nullptr) {
            return fail("a table inside a value");
        }
        if (!element) {
            table = open(*in, keys->back());
            return table != nullptr || fail("a table named as a value is");
        }
        auto found = std::ranges::find(in->keys, keys->back());
        if (found == in->keys.end()) {
            if (!takes_a_key(*in)) {
                return false;
            }
            in->keys.push_back(keys->back());
            in->items.emplace_back().kind = Kind::array;
            found = std::prev(in->keys.end());
        }
        auto& array = in->items[static_cast<std::size_t>(found - in->keys.begin())];
        if (array.kind != Kind::array) {
            return fail("an array of tables named as a value is");
        }
        table = &array.items.emplace_back();
        return true;
    }

    bool pair(TomlValue& table) {
        const auto keys = path();
        if (!keys) {
            return false;
        }
        if (!eat("=")) {
            return fail("no `=` after a key");
        }
        TomlValue value;
        if (!read(value)) {
            return false;
        }
        auto* const in = holder(table, *keys);
        if (in == nullptr || std::ranges::find(in->keys, keys->back()) != in->keys.end()) {
            return fail("`" + keys->back() + "` is set twice");
        }
        if (!takes_a_key(*in)) {
            return false;
        }
        in->keys.push_back(keys->back());
        in->items.push_back(std::move(value));
        return true;
    }

    bool read(TomlValue& out) {
        space();
        const char c = peek();
        if (c == '"' || c == '\'') {
            out.kind = Kind::string;
            return quoted(out.text, true);
        }
        if (c == '[' || c == '{') {
            if (++depth_ > kMaxDepth) {
                return fail("values nested too deep");
            }
            const bool read = c == '[' ? array(out) : inline_table(out);
            --depth_;
            return read;
        }
        const auto end = text_.find_first_of(",]}#\r\n", at_);
        auto word = text_.substr(at_, end == std::string_view::npos ? end : end - at_);
        while (word.ends_with(' ') || word.ends_with('\t')) {
            word.remove_suffix(1);
        }
        if (word.empty()) {
            return fail("no value");
        }
        // Of the bare values only a date has a space in it: `1979-05-27 07:32:00`.
        const auto gap = word.find_first_of(" \t");
        if (gap != std::string_view::npos &&
            (gap != std::size("yyyy-mm-dd") - 1 || word[4] != '-' ||
             word.find_first_of(" \t", gap + 1) != std::string_view::npos)) {
            return fail("more than one value");
        }
        at_ += word.size();
        out.kind = word == "true" || word == "false" ? Kind::boolean : Kind::other;
        out.truth = word == "true";
        out.text = word;
        return true;
    }

    bool array(TomlValue& out) {
        out.kind = Kind::array;
        eat("[");
        for (blank_lines(); !eat("]"); blank_lines()) {
            if (!read(out.items.emplace_back())) {
                return false;
            }
            blank_lines();
            if (!eat(",") && peek() != ']') {
                return fail("no `,` or `]` in an array");
            }
        }
        return true;
    }

    bool inline_table(TomlValue& out) {
        eat("{");
        for (blank_lines(); !eat("}"); blank_lines()) {
            if (!pair(out)) {
                return false;
            }
            blank_lines();
            if (!eat(",") && peek() != '}') {
                return fail("no `,` or `}` in an inline table");
            }
        }
        return true;
    }

    /// A string in either quote; `lines`: it may be a multi-line one.
    bool quoted(std::string& out, bool lines) {
        const char quote = text_[at_];
        const std::string three(3, quote);
        const bool several = lines && eat(three);
        if (several) {
            newline(); // the first line end is no part of it
        } else {
            ++at_;
        }
        while (at_ < text_.size() && (several || peek() != '\n')) {
            if (several ? text_.substr(at_).starts_with(three) : peek() == quote) {
                at_ += several ? 3U : 1U;
                for (int i = 0; several && i < 2 && peek() == quote; ++i) {
                    out += text_[at_++]; // `""""` ends with a quote of its own
                }
                return true;
            }
            if (quote == '"' && peek() == '\\') {
                if (!escape(out)) {
                    return false;
                }
            } else {
                out += text_[at_++];
            }
        }
        return fail("a string that does not end");
    }

    bool escape(std::string& out) {
        ++at_;
        if (at_ == text_.size()) {
            return fail("a string that does not end");
        }
        const char c = text_[at_++];
        constexpr std::string_view names = "btnfre\"\\";
        constexpr std::string_view values = "\b\t\n\f\r\x1b\"\\";
        if (const auto i = names.find(c); i != std::string_view::npos && c != '\0') {
            out += values[i];
            return true;
        }
        if (c == 'u' || c == 'U') {
            const auto digits = text_.substr(std::min(at_, text_.size()), c == 'u' ? 4 : 8);
            std::uint32_t cp = 0;
            const auto* const end = digits.data() + digits.size();
            const auto [stop, error] = std::from_chars(digits.data(), end, cp, 16);
            if (error != std::errc{} || stop != end || cp > 0x10FFFFU) {
                return fail("a \\u that names no character");
            }
            at_ += digits.size();
            append_utf8(out, cp);
            return true;
        }
        // A backslash at the end of a line takes the white space after it.
        const auto next = text_.find_first_not_of(" \t\r\n", at_ - 1);
        if (std::string_view(" \t\r\n").find(c) != std::string_view::npos &&
            next != std::string_view::npos) {
            at_ = next;
            return true;
        }
        return fail("an unknown escape");
    }

    std::string_view text_;
    std::size_t at_ = 0;
    std::size_t depth_ = 0;
    std::string why_;
};

} // namespace

const TomlValue* TomlValue::at(std::initializer_list<std::string_view> path) const {
    const auto* value = this;
    for (const auto key : path) {
        const auto found = std::ranges::find(value->keys, key);
        if (value->kind != Kind::table || found == value->keys.end()) {
            return nullptr;
        }
        value = &value->items[static_cast<std::size_t>(found - value->keys.begin())];
    }
    return value;
}

std::string_view TomlValue::string_at(std::initializer_list<std::string_view> path) const {
    const auto* const value = at(path);
    return value != nullptr && value->kind == Kind::string ? std::string_view(value->text)
                                                           : std::string_view{};
}

bool TomlValue::bool_at(std::initializer_list<std::string_view> path, bool otherwise) const {
    const auto* const value = at(path);
    return value != nullptr && value->kind == Kind::boolean ? value->truth : otherwise;
}

core::Result<TomlValue> read_toml(std::string_view text) {
    return Reader(text).document();
}

} // namespace ulsp::analysis::resolve
