#include "engine/install/json_edit.hpp"

#include "engine/core/handles.hpp"
#include "engine/update/verify.hpp"
#include "install/json_scan.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace ulsp::install {
namespace {

using detail::Member;
using detail::Object;
using detail::Walk;
using detail::walk;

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

/// `items` after `before` on their line, or, when that is too long, a line for each: as biome
/// and prettier leave a file, so that neither rewrites what an install wrote.
std::string array_text(const std::vector<std::string>& items, bool multiline, std::size_t before,
                       const std::string& unit, const std::string& indent, std::string_view nl) {
    constexpr std::size_t longest_line = 80;
    std::string line = "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        line += (i == 0 ? "" : ", ") + json_quote(items[i]);
    }
    line += "]";
    if (!multiline || before + line.size() <= longest_line) {
        return line;
    }
    std::string out = "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        out.append(i == 0 ? "" : ",").append(nl).append(indent).append(unit);
        out += json_quote(items[i]);
    }
    return out + std::string(nl) + indent + "]";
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
            [&](const auto& v) {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, std::string>) {
                    out += json_quote(v);
                } else if constexpr (std::is_same_v<T, bool>) {
                    out += v ? "true" : "false";
                } else {
                    const std::string inner = indent + unit;
                    const std::size_t before = inner.size() + json_quote(value[i].key).size() + 2;
                    out += array_text(v, multiline, before, unit, inner, nl);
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
using MemberValue = std::variant<FlatObject, RawJson>;

std::string member_text(std::span<const std::string> keys, const MemberValue& value, bool multiline,
                        const std::string& unit, const std::string& indent, std::string_view nl) {
    const std::string head = json_quote(keys.front()) + ": ";
    if (keys.size() == 1) {
        if (const auto* raw = std::get_if<RawJson>(&value)) {
            return head + raw->text;
        }
        return head + render(std::get<FlatObject>(value), multiline, unit, indent, nl);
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

namespace {

core::Result<std::string> insert_value(std::string_view text, std::span<const std::string> path,
                                       std::string_view name, const MemberValue& value) {
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        return insert_value("{}\n", path, name, value);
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

} // namespace

core::Result<std::string> insert_member(std::string_view text, std::span<const std::string> path,
                                        std::string_view name, const FlatObject& value) {
    return insert_value(text, path, name, value);
}

core::Result<std::string> insert_member(std::string_view text, std::span<const std::string> path,
                                        std::string_view name, const RawJson& value) {
    return insert_value(text, path, name, value);
}

core::Result<std::optional<std::string>>
member_value(std::string_view text, std::span<const std::string> path, std::string_view name) {
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        return std::optional<std::string>{};
    }
    core::Result<Walk> walked = walk(text, path);
    if (!walked) {
        return core::fail(walked.error());
    }
    const Walk& w = walked.value();
    if (w.matched < path.size()) {
        return std::optional<std::string>{};
    }
    const auto& members = w.objects.back().members;
    const auto it = std::ranges::find(members, name, &Member::key);
    if (it == members.end()) {
        return std::optional<std::string>{};
    }
    return std::optional<std::string>(
        text.substr(it->value_begin, it->value_end - it->value_begin));
}

namespace {

/// The comma between two members, or after the last: not one in a comment.
std::optional<std::size_t> comma_in(std::string_view text, std::size_t from, std::size_t to) {
    for (std::size_t at = from; at < to; ++at) {
        if (text[at] == ',') {
            return at;
        }
        if (text.substr(at, 2) == "//") {
            at = std::min(text.find('\n', at), to);
        } else if (text.substr(at, 2) == "/*") {
            at = std::min(text.find("*/", at + 2), to) + 1;
        }
    }
    return std::nullopt;
}

/// `text` without `members[i]` and one comma: the comments on both sides are the user's.
std::string without_member(std::string_view text, const Object& target, std::size_t i) {
    const auto& members = target.members;
    const Member& gone = members[i];
    const std::size_t before = i > 0 ? members[i - 1].value_end : target.open + 1;
    const std::size_t after = i + 1 < members.size() ? members[i + 1].key_begin : target.close;
    const bool alone_before = blank(text.substr(before, gone.key_begin - before));
    const bool alone_after = blank(text.substr(gone.value_end, after - gone.value_end));
    const auto next_comma = comma_in(text, gone.value_end, after);
    std::string out(text);
    if (alone_before && (i > 0 || (members.size() == 1 && !alone_after && !next_comma))) {
        return out.erase(before, gone.value_end - before); // what insert_value put there
    }
    if (alone_after && i + 1 < members.size()) {
        return out.erase(gone.key_begin, after - gone.key_begin);
    }
    if (alone_before && alone_after) {
        return out.erase(before, after - before);
    }
    if (next_comma) {
        out.erase(*next_comma, 1);
    }
    std::size_t begin = gone.key_begin;
    std::size_t end = std::min(out.find_first_not_of(" \t", gone.value_end), out.size());
    const auto indent = line_indent(out, begin);
    if (indent && (out.compare(end, 1, "\n") == 0 || out.compare(end, 2, "\r\n") == 0)) {
        begin -= indent->size(); // its line goes with it
        end = out.find('\n', end) + 1;
    }
    out.erase(begin, end - begin);
    const auto last_comma =
        next_comma ? std::nullopt : comma_in(text, before, gone.key_begin); // now a trailing one
    if (last_comma) {
        out.erase(*last_comma, 1);
    }
    return out;
}

} // namespace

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
    return without_member(text, target, static_cast<std::size_t>(it - target.members.begin()));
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

namespace {

/// Object keys sorted. What install writes is shallow: deeper values are unrecognized.
yyjson_mut_val* canonical_value(yyjson_mut_doc* doc, yyjson_val* values, unsigned depth) {
    if (depth == 0) {
        return nullptr;
    }
    if (yyjson_is_obj(values)) {
        std::vector<std::pair<yyjson_val*, yyjson_val*>> fields;
        fields.reserve(yyjson_obj_size(values));
        yyjson_obj_iter it = yyjson_obj_iter_with(values);
        while (auto* key = yyjson_obj_iter_next(&it)) {
            fields.emplace_back(key, yyjson_obj_iter_get_val(key));
        }
        std::ranges::stable_sort(fields, {}, [](const auto& field) {
            return std::string_view(yyjson_get_str(field.first), yyjson_get_len(field.first));
        });
        auto* object = yyjson_mut_obj(doc);
        for (const auto& [key, value] : fields) {
            if (!yyjson_mut_obj_add(object, yyjson_val_mut_copy(doc, key),
                                    canonical_value(doc, value, depth - 1))) {
                return nullptr;
            }
        }
        return object;
    }
    if (yyjson_is_arr(values)) {
        auto* array = yyjson_mut_arr(doc);
        yyjson_arr_iter it = yyjson_arr_iter_with(values);
        while (auto* value = yyjson_arr_iter_next(&it)) {
            if (!yyjson_mut_arr_append(array, canonical_value(doc, value, depth - 1))) {
                return nullptr;
            }
        }
        return array;
    }
    return yyjson_val_mut_copy(doc, values);
}

} // namespace

std::string value_digest(std::string_view value) {
    const core::YyjsonDoc doc(
        yyjson_read(value.data(), value.size(),
                    YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS));
    const core::Handle<yyjson_mut_doc, yyjson_mut_doc_free> sorted(doc ? yyjson_mut_doc_new(nullptr)
                                                                       : nullptr);
    auto* root =
        sorted ? canonical_value(sorted.get(), yyjson_doc_get_root(doc.get()), 32) : nullptr;
    std::size_t length = 0;
    const core::Handle<char, std::free> compact(root ? yyjson_mut_val_write(root, 0, &length)
                                                     : nullptr);
    return update::sha256_hex(compact ? std::string_view(compact.get(), length) : value);
}

} // namespace ulsp::install
