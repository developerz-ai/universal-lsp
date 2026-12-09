#include "install/json_scan.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <variant>

namespace ulsp::install::detail {
namespace {

constexpr int kMaxDepth = 512;

/// A JSONC reader that records where things are instead of what they mean.
class Scanner {
public:
    explicit Scanner(std::string_view text) : text_(text) {}

    core::Result<Object> object_at(std::size_t open) {
        pos_ = open;
        Object object;
        if (core::Result<std::monostate> ok = parse_object(object, 0); !ok) {
            return core::fail(ok.error());
        }
        return object;
    }

    /// The first non-blank, non-comment position at or after `from`.
    core::Result<std::size_t> skip_from(std::size_t from) {
        pos_ = from;
        if (core::Result<std::monostate> ok = skip(); !ok) {
            return core::fail(ok.error());
        }
        return pos_;
    }

private:
    core::ConfigError error(const std::string& problem) const {
        const std::string_view before = text_.substr(0, std::min(pos_, text_.size()));
        const auto line = std::ranges::count(before, '\n') + 1;
        const std::size_t newline = before.rfind('\n');
        const std::size_t column = pos_ - (newline == std::string_view::npos ? 0 : newline + 1) + 1;
        return core::ConfigError("install::json_edit",
                                 "line " + std::to_string(line) + ", column " +
                                     std::to_string(column) + ": " + problem,
                                 "fix the file's JSON by hand, then run the command again");
    }

    core::Result<std::monostate> skip() {
        while (pos_ < text_.size()) {
            const char c = text_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos_;
            } else if (text_.substr(pos_, 2) == "//") {
                const std::size_t end = text_.find('\n', pos_);
                pos_ = end == std::string_view::npos ? text_.size() : end + 1;
            } else if (text_.substr(pos_, 2) == "/*") {
                const std::size_t end = text_.find("*/", pos_ + 2);
                if (end == std::string_view::npos) {
                    return core::fail(error("unterminated /* comment"));
                }
                pos_ = end + 2;
            } else {
                break;
            }
        }
        return std::monostate{};
    }

    core::Result<std::uint32_t> hex4() {
        if (pos_ + 4 > text_.size()) {
            return core::fail(error("truncated \\u escape"));
        }
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const char h = text_[pos_++];
            const int d = h >= '0' && h <= '9'   ? h - '0'
                          : h >= 'a' && h <= 'f' ? h - 'a' + 10
                          : h >= 'A' && h <= 'F' ? h - 'A' + 10
                                                 : -1;
            if (d < 0) {
                return core::fail(error("bad \\u escape"));
            }
            v = v * 16 + static_cast<std::uint32_t>(d);
        }
        return v;
    }

    static void append_utf8(std::string& out, std::uint32_t cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6U));
            out += static_cast<char>(0x80 | (cp & 0x3FU));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12U));
            out += static_cast<char>(0x80 | ((cp >> 6U) & 0x3FU));
            out += static_cast<char>(0x80 | (cp & 0x3FU));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18U));
            out += static_cast<char>(0x80 | ((cp >> 12U) & 0x3FU));
            out += static_cast<char>(0x80 | ((cp >> 6U) & 0x3FU));
            out += static_cast<char>(0x80 | (cp & 0x3FU));
        }
    }

    core::Result<std::string> parse_string() {
        std::string out;
        ++pos_; // opening quote
        while (pos_ < text_.size()) {
            const char c = text_[pos_++];
            if (c == '"') {
                return out;
            }
            if (c == '\\') {
                if (pos_ >= text_.size()) {
                    break;
                }
                const char escaped = text_[pos_++];
                if (escaped == 'u') {
                    // Decoded, so `\u0050reToolUse` is the key `PreToolUse`.
                    auto unit = hex4();
                    if (!unit) {
                        return core::fail(unit.error());
                    }
                    std::uint32_t cp = unit.value();
                    if (cp >= 0xD800 && cp < 0xDC00 && text_.substr(pos_, 2) == "\\u") {
                        pos_ += 2;
                        auto low = hex4();
                        if (!low) {
                            return core::fail(low.error());
                        }
                        cp = 0x10000 + ((cp - 0xD800) << 10U) + (low.value() - 0xDC00);
                    }
                    append_utf8(out, cp);
                    continue;
                }
                switch (escaped) {
                case 'n':
                    out += '\n';
                    break;
                case 't':
                    out += '\t';
                    break;
                case 'r':
                    out += '\r';
                    break;
                case 'b':
                    out += '\b';
                    break;
                case 'f':
                    out += '\f';
                    break;
                default:
                    out += escaped;
                    break; // " \\ /
                }
                continue;
            }
            out += c;
        }
        return core::fail(error("unterminated string"));
    }

    core::Result<std::monostate> parse_value(int depth) {
        if (depth > kMaxDepth) {
            return core::fail(error("nesting deeper than " + std::to_string(kMaxDepth)));
        }
        if (pos_ >= text_.size()) {
            return core::fail(error("expected a value, found the end of the file"));
        }
        const char c = text_[pos_];
        if (c == '{') {
            Object ignored;
            return parse_object(ignored, depth + 1);
        }
        if (c == '[') {
            ++pos_;
            while (true) {
                if (auto ok = skip(); !ok) {
                    return ok;
                }
                if (pos_ < text_.size() && text_[pos_] == ']') {
                    ++pos_;
                    return std::monostate{};
                }
                if (auto ok = parse_value(depth + 1); !ok) {
                    return ok;
                }
                if (auto ok = skip(); !ok) {
                    return ok;
                }
                if (pos_ < text_.size() && text_[pos_] == ',') {
                    ++pos_;
                } else if (pos_ >= text_.size() || text_[pos_] != ']') {
                    return core::fail(error("expected ',' or ']' in an array"));
                }
            }
        }
        if (c == '"') {
            core::Result<std::string> s = parse_string();
            if (!s) {
                return core::fail(s.error());
            }
            return std::monostate{};
        }
        const std::size_t start = pos_;
        while (pos_ < text_.size() &&
               std::string_view(",]} \t\r\n/").find(text_[pos_]) == std::string_view::npos) {
            ++pos_;
        }
        if (pos_ == start) {
            return core::fail(error(std::string("unexpected '") + c + "'"));
        }
        return std::monostate{};
    }

    core::Result<std::monostate> parse_object(Object& object, int depth) {
        if (pos_ >= text_.size() || text_[pos_] != '{') {
            return core::fail(error("expected an object"));
        }
        object.open = pos_++;
        while (true) {
            if (auto ok = skip(); !ok) {
                return ok;
            }
            if (pos_ < text_.size() && text_[pos_] == '}') {
                object.close = pos_++;
                return std::monostate{};
            }
            if (pos_ >= text_.size() || text_[pos_] != '"') {
                return core::fail(error("expected a quoted key or '}'"));
            }
            Member member;
            member.key_begin = pos_;
            core::Result<std::string> key = parse_string();
            if (!key) {
                return core::fail(key.error());
            }
            member.key = std::move(key).value();
            if (auto ok = skip(); !ok) {
                return ok;
            }
            if (pos_ >= text_.size() || text_[pos_] != ':') {
                return core::fail(error("expected ':' after a key"));
            }
            ++pos_;
            if (auto ok = skip(); !ok) {
                return ok;
            }
            member.value_begin = pos_;
            if (auto ok = parse_value(depth); !ok) {
                return ok;
            }
            member.value_end = pos_;
            object.members.push_back(std::move(member));
            if (auto ok = skip(); !ok) {
                return ok;
            }
            if (pos_ < text_.size() && text_[pos_] == ',') {
                ++pos_;
            } else if (pos_ >= text_.size() || text_[pos_] != '}') {
                return core::fail(error("expected ',' or '}' in an object"));
            }
        }
    }

    std::string_view text_;
    std::size_t pos_ = 0;
};

} // namespace

core::Result<Walk> walk(std::string_view text, std::span<const std::string> path) {
    Scanner scanner(text);
    core::Result<std::size_t> root = scanner.skip_from(0);
    if (!root) {
        return core::fail(root.error());
    }
    Walk out;
    core::Result<Object> object = scanner.object_at(root.value());
    if (!object) {
        return core::fail(object.error());
    }
    out.objects.push_back(std::move(object).value());
    for (const std::string& key : path) {
        const auto& members = out.objects.back().members;
        const auto it = std::ranges::find(members, key, &Member::key);
        if (it == members.end()) {
            break;
        }
        if (text[it->value_begin] != '{') {
            return core::fail(core::ConfigError(
                "install::json_edit", "'" + key + "' is not an object",
                "fix that key by hand (it must hold an object), then run the command again"));
        }
        object = scanner.object_at(it->value_begin);
        if (!object) {
            return core::fail(object.error());
        }
        out.objects.push_back(std::move(object).value());
        ++out.matched;
    }
    return out;
}

} // namespace ulsp::install::detail
