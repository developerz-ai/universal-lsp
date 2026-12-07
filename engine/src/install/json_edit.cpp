#include "engine/install/json_edit.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <type_traits>
#include <utility>

namespace ulsp::install {
namespace {

constexpr int kMaxDepth = 512;

struct Member {
    std::string key;
    std::size_t key_begin = 0;
    std::size_t value_begin = 0;
    std::size_t value_end = 0;
};

struct Object {
    std::size_t open = 0;
    std::size_t close = 0;
    std::vector<Member> members;
};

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
                // Keys are compared against ASCII names; other escapes keep their text.
                out += escaped == 'n' ? '\n' : escaped == 't' ? '\t' : escaped;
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

/// The root object, then each object along `path`; stops at the first missing key.
struct Walk {
    std::vector<Object> objects; // objects[0] is the root
    std::size_t matched = 0;     // how many path keys exist
};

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

/// The whitespace that starts the line holding `at`, if only whitespace precedes it.
std::optional<std::string> line_indent(std::string_view text, std::size_t at) {
    const std::size_t newline = text.rfind('\n', at == 0 ? 0 : at - 1);
    const std::size_t start = (newline == std::string_view::npos || at == 0) ? 0 : newline + 1;
    const std::string_view prefix = text.substr(start, at - start);
    if (prefix.find_first_not_of(" \t") != std::string_view::npos) {
        return std::nullopt;
    }
    return std::string(prefix);
}

/// The file's indentation unit: the first indented line's leading whitespace.
std::string indent_unit(std::string_view text) {
    std::size_t at = 0;
    while ((at = text.find('\n', at)) != std::string_view::npos) {
        ++at;
        const std::size_t first = text.find_first_not_of(" \t", at);
        if (first != std::string_view::npos && first > at && text[first] != '\n' &&
            text[first] != '\r') {
            return std::string(text.substr(at, first - at));
        }
    }
    return "  ";
}

/// The file's own line ending, so a CRLF file stays CRLF.
std::string_view newline_of(std::string_view text) {
    return text.find("\r\n") != std::string_view::npos ? "\r\n" : "\n";
}

std::string render(const FlatObject& value, bool multiline, const std::string& unit,
                   const std::string& indent, std::string_view nl) {
    if (value.empty()) {
        return "{}";
    }
    std::string out = "{";
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (multiline) {
            out += nl;
            out += indent;
            out += unit;
        } else if (i > 0) {
            out += ' ';
        }
        out += json_quote(value[i].key);
        out += ": ";
        std::visit(
            [&out](const auto& v) {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, std::string>) {
                    out += json_quote(v);
                } else if constexpr (std::is_same_v<T, bool>) {
                    out += v ? "true" : "false";
                } else {
                    out += "[";
                    for (std::size_t j = 0; j < v.size(); ++j) {
                        out += (j == 0 ? "" : ", ") + json_quote(v[j]);
                    }
                    out += "]";
                }
            },
            value[i].value);
        out += i + 1 < value.size() ? "," : "";
    }
    return out + (multiline ? std::string(nl) + indent + "}" : "}");
}

/// The leading whitespace of the line holding `at`, whatever follows it.
std::string leading_ws(std::string_view text, std::size_t at) {
    const std::size_t newline = at == 0 ? std::string_view::npos : text.rfind('\n', at - 1);
    const std::size_t start = newline == std::string_view::npos ? 0 : newline + 1;
    const std::size_t end = text.find_first_not_of(" \t", start);
    return std::string(text.substr(start, std::min(end, at) - start));
}

bool blank(std::string_view text) {
    return text.find_first_not_of(" \t\r\n,") == std::string_view::npos;
}

/// `"k1": { "k2": … "kn": value }` for the missing tail of a path.
std::string member_text(std::span<const std::string> keys, const FlatObject& value, bool multiline,
                        const std::string& unit, const std::string& indent, std::string_view nl) {
    const std::string head = json_quote(keys.front()) + ": ";
    if (keys.size() == 1) {
        return head + render(value, multiline, unit, indent, nl);
    }
    if (!multiline) {
        return head + "{" + member_text(keys.subspan(1), value, false, unit, indent, nl) + "}";
    }
    return head + "{" + std::string(nl) + indent + unit +
           member_text(keys.subspan(1), value, true, unit, indent + unit, nl) + std::string(nl) +
           indent + "}";
}

} // namespace

std::string json_quote(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\r':
            out += "\\r";
            break;
        default:
            out += c;
        }
    }
    return out + "\"";
}

core::Result<std::string> insert_member(std::string_view text, std::span<const std::string> path,
                                        std::string_view name, const FlatObject& value) {
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        return insert_member("{}\n", path, name, value);
    }
    core::Result<Walk> walked = walk(text, path);
    if (!walked) {
        return core::fail(walked.error());
    }
    const Walk& w = walked.value();
    const Object& target = w.objects.back();
    std::vector<std::string> keys(path.begin() + static_cast<std::ptrdiff_t>(w.matched),
                                  path.end());
    keys.emplace_back(name);
    if (w.matched == path.size() &&
        std::ranges::find(target.members, keys.back(), &Member::key) != target.members.end()) {
        return core::fail(core::ConfigError(
            "install::json_edit", "'" + std::string(name) + "' is already configured",
            "it was not written by `ulsp install` (or its record is gone); remove it by hand "
            "or leave it"));
    }
    const std::string unit = indent_unit(text);
    const std::string nl(newline_of(text));
    std::string out(text);
    if (!target.members.empty()) {
        const Member& last = target.members.back();
        const std::optional<std::string> indent =
            line_indent(text, target.members.front().key_begin);
        const std::string inserted =
            indent ? "," + nl + *indent + member_text(keys, value, true, unit, *indent, nl)
                   : ", " + member_text(keys, value, false, unit, "", nl);
        out.insert(last.value_end, inserted);
        return out;
    }
    const std::string base = leading_ws(text, target.open);
    const std::string indent = base + unit;
    const std::string member = nl + indent + member_text(keys, value, true, unit, indent, nl);
    const std::string_view interior = text.substr(target.open + 1, target.close - target.open - 1);
    if (blank(interior)) {
        out.replace(target.open + 1, interior.size(), member + nl + base);
    } else {
        out.insert(target.open + 1, member); // keep the comments that follow
    }
    return out;
}

core::Result<std::string> remove_member(std::string_view text, std::span<const std::string> path,
                                        std::string_view name) {
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        return std::string(text);
    }
    core::Result<Walk> walked = walk(text, path);
    if (!walked) {
        return core::fail(walked.error());
    }
    const Walk& w = walked.value();
    if (w.matched < path.size()) {
        return std::string(text);
    }
    const Object& target = w.objects.back();
    const auto it = std::ranges::find(target.members, name, &Member::key);
    if (it == target.members.end()) {
        return std::string(text);
    }
    const auto i = static_cast<std::size_t>(it - target.members.begin());
    std::string out(text);
    if (i > 0) {
        const std::size_t from = target.members[i - 1].value_end;
        out.erase(from, it->value_end - from);
    } else if (target.members.size() > 1) {
        out.erase(it->key_begin, target.members[1].key_begin - it->key_begin);
    } else if (blank(text.substr(target.open + 1, it->key_begin - target.open - 1)) &&
               blank(text.substr(it->value_end, target.close - it->value_end))) {
        out.erase(target.open + 1, target.close - target.open - 1);
    } else {
        std::size_t end = it->value_end;
        const std::size_t next = text.find_first_not_of(" \t\r\n", end);
        if (next != std::string_view::npos && text[next] == ',') {
            end = next + 1;
        }
        out.erase(it->key_begin, end - it->key_begin);
    }
    return out;
}

core::Result<bool> has_member(std::string_view text, std::span<const std::string> path,
                              std::string_view name) {
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        return false;
    }
    core::Result<Walk> walked = walk(text, path);
    if (!walked) {
        return core::fail(walked.error());
    }
    const Walk& w = walked.value();
    return w.matched == path.size() &&
           std::ranges::find(w.objects.back().members, name, &Member::key) !=
               w.objects.back().members.end();
}

core::Result<bool> is_empty_object(std::string_view text, std::span<const std::string> path) {
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        return false;
    }
    core::Result<Walk> walked = walk(text, path);
    if (!walked) {
        return core::fail(walked.error());
    }
    return walked.value().matched == path.size() && walked.value().objects.back().members.empty();
}

} // namespace ulsp::install
