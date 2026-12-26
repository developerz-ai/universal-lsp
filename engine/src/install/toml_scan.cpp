#include "toml_scan.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <utility>
#include <vector>

namespace ulsp::install::detail {
namespace {

using Path = std::vector<std::string>;

class Scanner {
public:
    Scanner(std::string_view text, std::span<const std::string> wanted)
        : text_(text), wanted_(wanted) {
        if (text_.starts_with("\xEF\xBB\xBF")) {
            at_ = 3;
        }
    }

    TomlPlace run() {
        for (skip_blank(true); at_ < text_.size(); skip_blank(true)) {
            if (peek() == '[') {
                header();
            } else {
                pair(table_);
            }
            skip_blank(false);
            if (at_ < text_.size() && peek() != '\n') {
                refuse("expected the end of the line");
            }
        }
        return place_;
    }

private:
    char peek(std::size_t ahead = 0) const noexcept {
        return at_ + ahead < text_.size() ? text_[at_ + ahead] : '\0';
    }

    [[noreturn]] void refuse(const std::string& problem) const {
        throw core::ConfigError("install::toml_scan",
                                "line " + std::to_string(line()) + ": " + problem,
                                "repair the file, then run the command again");
    }

    std::size_t line() const {
        const auto before = text_.substr(0, std::min(at_, text_.size()));
        return 1 + static_cast<std::size_t>(std::ranges::count(before, '\n'));
    }

    /// Spaces and comments, and with `lines` the ends of lines too.
    void skip_blank(bool lines) {
        for (; at_ < text_.size(); ++at_) {
            if (peek() == '#') {
                at_ = std::min(text_.find('\n', at_), text_.size());
                if (!lines || at_ == text_.size()) {
                    return;
                }
            }
            const char c = peek();
            if (c != ' ' && c != '\t' && c != '\r' && (c != '\n' || !lines)) {
                return;
            }
        }
    }

    void expect(char c) {
        if (peek() != c) {
            refuse(std::string("expected '") + c + "'");
        }
        ++at_;
    }

    void header() {
        const bool of_array = peek(1) == '[';
        at_ += of_array ? 2 : 1;
        table_ = key();
        const std::size_t defined_on = line();
        expect(']');
        if (of_array) {
            expect(']');
        }
        // `[mcp_servers]` leaves the place open, and so does a table below it, the user's
        // `[mcp_servers.ulsp.env]`; `[[mcp_servers]]` makes it a list.
        if (table_.size() <= wanted_.size()) {
            found(table_, defined_on, of_array);
        }
    }

    /// `key = value`, in the table `above`.
    void pair(const Path& above) {
        Path path = above;
        const std::size_t defined_on = line();
        for (std::string& part : key()) {
            path.push_back(std::move(part));
        }
        expect('=');
        if (above.size() < wanted_.size()) { // else `above` says it, or is a table below
            found(path, defined_on, true);
        }
        value(&path);
    }

    /// Something defines `path`; `is_value`: no header can add to it.
    void found(const Path& path, std::size_t defined_on, bool is_value) {
        const auto common = std::min(path.size(), wanted_.size());
        if (!std::equal(path.begin(), path.begin() + static_cast<std::ptrdiff_t>(common),
                        wanted_.begin())) {
            return;
        }
        if (path.size() >= wanted_.size()) {
            if (place_.state != TomlPlace::State::defined) {
                place_ = {TomlPlace::State::defined, defined_on};
            }
        } else if (is_value && place_.state == TomlPlace::State::open) {
            place_ = {TomlPlace::State::closed, defined_on};
        }
    }

    Path key() {
        Path path;
        do {
            if (!path.empty()) {
                ++at_; // the dot
            }
            skip_blank(false);
            path.push_back(peek() == '"' || peek() == '\'' ? quoted() : bare());
            skip_blank(false);
        } while (peek() == '.');
        return path;
    }

    std::string bare() {
        const std::size_t begin = at_;
        while (at_ < text_.size() &&
               std::string_view(" \t\r\n.=[]{}\"'#,").find(peek()) == std::string_view::npos) {
            ++at_;
        }
        if (at_ == begin) {
            refuse("expected a key");
        }
        return std::string(text_.substr(begin, at_ - begin));
    }

    /// A string on one line, as a key or a value.
    std::string quoted() {
        const char quote = peek();
        std::string out;
        for (++at_; peek() != quote; ++at_) {
            if (at_ >= text_.size() || peek() == '\n') {
                refuse("a string has no end");
            }
            if (quote == '"' && peek() == '\\') {
                ++at_;
                out += escaped();
            } else {
                out += peek();
            }
        }
        ++at_;
        return out;
    }

    /// The character after a backslash. One outside ASCII stays spelled out: it is in
    /// no name looked for here.
    std::string escaped() {
        const std::size_t digits = peek() == 'u' ? 4 : peek() == 'U' ? 8 : 0;
        const std::string_view spelled = text_.substr(std::min(at_ + 1, text_.size()), digits);
        std::uint32_t code = 0;
        if (digits != 0 && spelled.size() == digits &&
            std::from_chars(spelled.data(), spelled.data() + digits, code, 16).ptr ==
                spelled.data() + digits) {
            at_ += digits;
            return code < 0x80 ? std::string(1, static_cast<char>(code)) : std::string(spelled);
        }
        return std::string(1, peek());
    }

    void multiline() {
        const std::string end(3, peek());
        for (at_ += 3; !text_.substr(std::min(at_, text_.size())).starts_with(end); ++at_) {
            if (at_ >= text_.size()) {
                refuse("a string has no end");
            }
            if (end[0] == '"' && peek() == '\\') {
                ++at_; // what it escapes is no quote
            }
        }
        for (at_ += 3; peek() == end[0]; ++at_) { // `""""` ends with a quote of its own
        }
    }

    /// `path`: what the value defines; none for the elements of a list.
    void value(const Path* path) {
        if (++depth_ > 64) {
            refuse("values are nested too deeply");
        }
        skip_blank(false);
        const char c = peek();
        if (c == '{' || c == '[') {
            ++at_;
            const char close = c == '{' ? '}' : ']';
            for (skip_blank(true); peek() != close; skip_blank(true)) {
                if (c == '[') {
                    value(nullptr);
                } else {
                    static const Path nowhere{""}; // no name looked for is empty
                    pair(path != nullptr ? *path : nowhere);
                }
                skip_blank(true);
                if (peek() != close) {
                    expect(',');
                }
            }
            ++at_;
        } else if (c == '"' || c == '\'') {
            if (peek(1) == c && peek(2) == c) {
                multiline();
            } else {
                static_cast<void>(quoted());
            }
        } else {
            const std::size_t end = text_.find_first_of(",]}#\r\n", at_);
            if (end == at_ || at_ >= text_.size()) {
                refuse("expected a value");
            }
            at_ = std::min(end, text_.size());
        }
        --depth_;
    }

    std::string_view text_;
    std::span<const std::string> wanted_;
    std::size_t at_ = 0;
    std::size_t depth_ = 0;
    Path table_;
    TomlPlace place_;
};

} // namespace

core::Result<TomlPlace> place_for_table(std::string_view text, std::span<const std::string> path) {
    try {
        return Scanner(text, path).run();
    } catch (const core::ConfigError& unreadable) {
        return core::fail(unreadable);
    }
}

} // namespace ulsp::install::detail
