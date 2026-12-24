#include "workspace/toml_lite.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <system_error>
#include <utility>

namespace ulsp::workspace::toml {
namespace {

constexpr std::string_view seam = "workspace::toml";

bool is_bare_key_char(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-';
}

bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class Parser {
public:
    Parser(std::string_view text, std::string_view source) : text_(text), source_(source) {}

    Document run() {
        Document doc;
        doc.emplace("", Table{});
        Table* table = &doc.at("");
        std::string table_name;
        while (!at_end()) {
            skip_blank();
            if (at_end()) {
                break;
            }
            if (peek() == '\n') {
                advance();
                continue;
            }
            if (peek() == '#') {
                skip_comment();
                continue;
            }
            if (peek() == '[') {
                table_name = parse_header();
                const auto [it, inserted] = doc.emplace(table_name, Table{line_, {}});
                if (!inserted) {
                    error("table [" + table_name + "] is declared twice",
                          "merge both [" + table_name + "] sections into one");
                }
                table = &it->second;
                end_of_line(table_name);
                continue;
            }
            parse_key_value(*table, table_name);
        }
        return doc;
    }

private:
    [[noreturn]] void error(const std::string& problem, const std::string& fix) const {
        throw core::ConfigError(std::string(seam),
                                std::string(source_) + ":" + std::to_string(line_) + ": " + problem,
                                fix);
    }

    bool at_end() const noexcept { return pos_ >= text_.size(); }

    char peek() const noexcept { return at_end() ? '\0' : text_[pos_]; }

    void advance() noexcept {
        if (text_[pos_] == '\n') {
            ++line_;
        }
        ++pos_;
    }

    void skip_blank() noexcept {
        while (!at_end() && (peek() == ' ' || peek() == '\t' || peek() == '\r')) {
            advance();
        }
    }

    void skip_comment() noexcept {
        while (!at_end() && peek() != '\n') {
            advance();
        }
    }

    /// After a header or value: blanks, an optional comment, then newline or EOF.
    void end_of_line(const std::string& what) {
        skip_blank();
        if (peek() == '#') {
            skip_comment();
        }
        if (!at_end() && peek() != '\n') {
            error("unexpected text after '" + what + "'", "put one key or table header per line");
        }
    }

    std::string parse_header() {
        advance(); // '['
        if (peek() == '[') {
            error("arrays of tables ([[...]]) are not supported",
                  "use a single [table]; see docs/engine/config.md");
        }
        std::string name;
        for (;;) {
            skip_blank();
            const std::string segment = parse_bare_key();
            if (segment.empty()) {
                error("table header needs a bare name ([a-zA-Z0-9_-] segments joined by '.')",
                      "write the header as [name] or [name.sub]");
            }
            name += segment;
            skip_blank();
            if (peek() == '.') {
                advance();
                name += '.';
                continue;
            }
            if (peek() != ']') {
                error("unterminated table header '[" + name + "'", "close it with ']'");
            }
            advance();
            return name;
        }
    }

    std::string parse_bare_key() {
        std::string key;
        while (!at_end() && is_bare_key_char(peek())) {
            key.push_back(peek());
            advance();
        }
        return key;
    }

    void parse_key_value(Table& table, const std::string& table_name) {
        const unsigned key_line = line_;
        std::string key;
        if (peek() == '"') {
            key = parse_basic_string("a quoted key");
        } else if (peek() == '\'') {
            key = parse_literal_string("a quoted key");
        } else {
            key = parse_bare_key();
        }
        const std::string full = table_name.empty() ? key : table_name + "." + key;
        if (key.empty()) {
            error("expected a key, a [table] header or a comment",
                  "write `key = value`; bare keys use [a-zA-Z0-9_-], others need quotes");
        }
        skip_blank();
        if (peek() == '.') {
            error("dotted key '" + full + ".…' is not supported",
                  "declare a [" + full + "] table and put the key inside it");
        }
        if (peek() != '=') {
            error("expected '=' after key '" + full + "'", "write `" + key + " = value`");
        }
        advance();
        skip_blank();
        Value value = parse_value(full);
        if (table.find(key) != nullptr) {
            error("key '" + full + "' is set twice", "keep exactly one `" + key + " = ...`");
        }
        table.entries.emplace_back(std::move(key), Entry{std::move(value), key_line});
        end_of_line(full);
    }

    Value parse_value(const std::string& key) {
        const char c = peek();
        if (c == '"') {
            return parse_basic_string(key);
        }
        if (c == '\'') {
            return parse_literal_string(key);
        }
        if (c == '[') {
            return parse_array(key);
        }
        if (text_.substr(pos_).starts_with("true")) {
            pos_ += 4;
            return true;
        }
        if (text_.substr(pos_).starts_with("false")) {
            pos_ += 5;
            return false;
        }
        if (is_digit(c) || c == '+' || c == '-') {
            return parse_integer(key);
        }
        if (c == '{') {
            error("inline tables are not supported (key '" + key + "')",
                  "use a [table] section; see docs/engine/config.md");
        }
        error("missing or unsupported value for key '" + key + "'",
              "use a \"string\", an [\"array\", \"of strings\"], true/false or an integer");
    }

    std::int64_t parse_integer(const std::string& key) {
        std::string digits;
        if (peek() == '+' || peek() == '-') {
            if (peek() == '-') {
                digits.push_back('-');
            }
            advance();
        }
        bool last_digit = false;
        while (!at_end() && (is_digit(peek()) || peek() == '_')) {
            if (peek() == '_') {
                if (!last_digit) {
                    error("misplaced '_' in integer for key '" + key + "'",
                          "underscores go between digits: 1_000");
                }
                last_digit = false;
            } else {
                digits.push_back(peek());
                last_digit = true;
            }
            advance();
        }
        const std::string_view body =
            std::string_view(digits).substr(digits.starts_with('-') ? 1 : 0);
        if (!last_digit || body.empty() || (body.size() > 1 && body.front() == '0') ||
            (!at_end() && (peek() == '.' || peek() == 'e' || peek() == 'E' || peek() == ':'))) {
            error("value for key '" + key + "' is not a decimal integer",
                  "floats, dates and leading zeros are not supported; write e.g. 150");
        }
        std::int64_t out = 0;
        const auto [end, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), out);
        if (ec != std::errc{} || end != digits.data() + digits.size()) {
            error("integer for key '" + key + "' is out of range", "use a value within int64");
        }
        return out;
    }

    std::string parse_basic_string(const std::string& key) {
        if (text_.substr(pos_).starts_with("\"\"\"")) {
            error("multi-line strings are not supported (key '" + key + "')",
                  "write the value on one line");
        }
        advance(); // '"'
        std::string out;
        for (;;) {
            if (at_end() || peek() == '\n') {
                error("unterminated string for key '" + key + "'", "close it with '\"'");
            }
            const char c = peek();
            advance();
            if (c == '"') {
                return out;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            parse_escape(out, key);
        }
    }

    void parse_escape(std::string& out, const std::string& key) {
        const char e = peek();
        if (at_end() || e == '\n') {
            error("dangling '\\' in string for key '" + key + "'", "escape it as \\\\");
        }
        advance();
        switch (e) {
        case '"':
            out.push_back('"');
            return;
        case '\\':
            out.push_back('\\');
            return;
        case 'n':
            out.push_back('\n');
            return;
        case 't':
            out.push_back('\t');
            return;
        case 'r':
            out.push_back('\r');
            return;
        case 'u':
        case 'U': {
            const std::size_t width = e == 'u' ? 4 : 8;
            std::uint32_t cp = 0;
            const char* begin = text_.data() + pos_;
            const auto [end, ec] =
                std::from_chars(begin, begin + std::min(width, text_.size() - pos_), cp, 16);
            if (ec != std::errc{} || static_cast<std::size_t>(end - begin) != width ||
                cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
                error("bad \\" + std::string(1, e) + " escape in string for key '" + key + "'",
                      "write exactly " + std::to_string(width) +
                          " hex digits of a Unicode scalar value");
            }
            pos_ += width;
            append_utf8(out, cp);
            return;
        }
        default:
            error("unknown escape '\\" + std::string(1, e) + "' in string for key '" + key + "'",
                  "supported: \\\" \\\\ \\n \\t \\r \\uXXXX \\UXXXXXXXX; or use a 'literal'");
        }
    }

    std::string parse_literal_string(const std::string& key) {
        if (text_.substr(pos_).starts_with("'''")) {
            error("multi-line strings are not supported (key '" + key + "')",
                  "write the value on one line");
        }
        advance(); // '\''
        std::string out;
        for (;;) {
            if (at_end() || peek() == '\n') {
                error("unterminated string for key '" + key + "'", "close it with \"'\"");
            }
            const char c = peek();
            advance();
            if (c == '\'') {
                return out;
            }
            out.push_back(c);
        }
    }

    /// Blanks, newlines and comments between array elements.
    void skip_array_space() noexcept {
        for (;;) {
            skip_blank();
            if (peek() == '\n') {
                advance();
            } else if (peek() == '#') {
                skip_comment();
            } else {
                return;
            }
        }
    }

    std::vector<std::string> parse_array(const std::string& key) {
        advance(); // '['
        std::vector<std::string> out;
        for (;;) {
            skip_array_space();
            if (at_end()) {
                error("unterminated array for key '" + key + "'", "close it with ']'");
            }
            if (peek() == ']') {
                advance();
                return out;
            }
            if (peek() == '"') {
                out.push_back(parse_basic_string(key));
            } else if (peek() == '\'') {
                out.push_back(parse_literal_string(key));
            } else {
                error("array for key '" + key + "' holds a non-string",
                      "only arrays of strings are supported: [\"a\", \"b\"]");
            }
            skip_array_space();
            if (peek() == ',') {
                advance();
            } else if (peek() != ']') {
                error("expected ',' or ']' in array for key '" + key + "'",
                      "separate elements with commas");
            }
        }
    }

    std::string_view text_;
    std::string_view source_;
    std::size_t pos_ = 0;
    unsigned line_ = 1;
};

} // namespace

Document parse(std::string_view text, std::string_view source) {
    return Parser(text, source).run();
}

std::string_view type_name(const Value& value) noexcept {
    switch (value.index()) {
    case 0:
        return "boolean";
    case 1:
        return "integer";
    case 2:
        return "string";
    default:
        return "array of strings";
    }
}

} // namespace ulsp::workspace::toml
