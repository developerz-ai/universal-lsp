#include "doc_types.hpp"

#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "generator.hpp"

#include <algorithm>
#include <array>
#include <ranges>

namespace ulsp::analysis::types::detail {
namespace {

/// Far past what precedes a name on its line, and past a doc comment's length: more is not
/// read, so that a long line or a licence costs each declaration no more than this.
constexpr std::size_t kMaxHead = 256;
constexpr std::size_t kMaxComment = 4096;

bool letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '$';
}

bool space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

std::string_view trimmed(std::string_view s) {
    while (!s.empty() && space(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && space(s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

} // namespace

std::string_view doc_comment(std::string_view source, TSNode n) {
    auto end = std::min<std::size_t>(ts_node_start_byte(n), source.size());
    const auto stop = end > kMaxHead ? end - kMaxHead : 0;
    // `export const f = `: words, on this line.
    while (end > stop && source[end - 1] != '\n' &&
           (letter(source[end - 1]) ||
            std::string_view(" \t.=:#").find(source[end - 1]) != std::string_view::npos)) {
        --end;
    }
    while (end > 0 && space(source[end - 1])) {
        --end;
    }
    if (!source.substr(0, end).ends_with("*/")) {
        return {};
    }
    // Where it begins the tree says: there may be a `/*` in it, `src/*.ts`, or in a string before.
    for (; !ts_node_is_null(n) && ts_node_start_byte(n) >= end; n = parse::parent_of(n)) {
        for (const TSNode each : parse::siblings_before(n) | std::views::reverse) {
            if (ts_node_start_byte(each) >= end) {
                continue; // a word between the two
            }
            if (ts_node_end_byte(each) != end) {
                break;
            }
            const auto text = parse::node_text(each, source);
            const bool read = text.starts_with("/**") && text.size() <= kMaxComment;
            return read ? text : std::string_view{};
        }
    }
    return {};
}

std::string_view doc_type(std::string_view comment, std::string_view tag, std::string_view name) {
    for (std::size_t at = comment.find('@'); at != std::string_view::npos;
         at = comment.find('@', at + 1)) {
        auto rest = comment.substr(at + 1);
        if (!rest.starts_with(tag)) {
            continue;
        }
        rest.remove_prefix(tag.size());
        rest.remove_prefix(tag == "return" && rest.starts_with('s') ? 1 : 0); // one tag, both
        rest = trimmed(rest);
        if (rest.empty() || rest.front() != '{') {
            continue; // `@returns the item`, `@typedef {T}`
        }
        std::size_t depth = 0;
        const auto close = std::ranges::find_if(rest, [&](char c) {
            depth += c == '{' ? 1U : 0U;
            depth -= c == '}' ? 1U : 0U;
            return depth == 0;
        });
        if (close == rest.end()) {
            return {};
        }
        const auto type = rest.substr(1, static_cast<std::size_t>(close - rest.begin()) - 1);
        auto after = trimmed(rest.substr(type.size() + 2));
        after.remove_prefix(!after.empty() && after.front() == '[' ? 1 : 0); // `[repo]`: optional
        const auto spelled = after.substr(
            0, static_cast<std::size_t>(std::ranges::find_if_not(after, letter) - after.begin()));
        // `opts.repo` is a property of the parameter `opts`.
        if (name.empty() || (spelled == name && !after.substr(spelled.size()).starts_with('.'))) {
            return type;
        }
    }
    return {};
}

/// `inside`: of a `Promise<>`, which holds no other.
static DocName doc_name(std::string_view type, bool inside) {
    DocName out;
    type = trimmed(type);
    while (!type.empty() && (type.front() == '?' || type.front() == '!')) {
        out.nullable = out.nullable || type.front() == '?';
        type = trimmed(type.substr(1));
    }
    if (type.ends_with('=')) {
        out.nullable = true;
        type = trimmed(type.substr(0, type.size() - 1));
    }
    if (type.starts_with('(') && type.ends_with(')')) {
        type = trimmed(type.substr(1, type.size() - 2));
    }
    if (type.starts_with("Promise<") && type.ends_with('>')) {
        const auto inner = inside ? DocName{} : doc_name(type.substr(8, type.size() - 9), true);
        return {.name = inner.name, .nullable = false, .promised = !inside};
    }
    while (!type.empty()) {
        const auto bar = type.find('|');
        const auto each = trimmed(type.substr(0, bar));
        type = bar == std::string_view::npos ? std::string_view{} : type.substr(bar + 1);
        if (each == "null" || each == "undefined") {
            out.nullable = true;
        } else if (!out.name.empty() || each.empty() ||
                   !std::ranges::all_of(each, [](char c) { return letter(c) || c == '.'; }) ||
                   (each.front() >= '0' && each.front() <= '9')) {
            return {};
        } else {
            out.name = each;
        }
    }
    return out;
}

DocName doc_name(std::string_view type) {
    return doc_name(type, false);
}

TermId Generator::documented(TSNode n, std::string_view tag, int depth, std::string_view name) {
    if (!rules_.doc_types || ts_node_is_null(n)) {
        return kNoId;
    }
    const auto spelled = doc_type(doc_comment(source_, n), tag, name);
    if (spelled.empty()) {
        return kNoId;
    }
    const auto type = doc_name(spelled);
    constexpr std::array primitives{std::string_view{"string"}, std::string_view{"number"},
                                    std::string_view{"boolean"}};
    constexpr std::array anything{std::string_view{"any"},      std::string_view{"object"},
                                  std::string_view{"Object"},   std::string_view{"unknown"},
                                  std::string_view{"Function"}, std::string_view{"function"}};
    if (type.name.empty() || std::ranges::find(anything, type.name) != anything.end()) {
        return store_.unknown(); // it says something, which is not read: nothing is certain
    }
    auto out = std::ranges::find(primitives, type.name) != primitives.end()
                   ? store_.prim(type.name)
                   : named_type(type.name, depth);
    out = out == kNoId ? store_.nominal(store_.intern(type.name)) : out;
    if (type.promised) {
        const std::vector<TermId> value{out};
        out = store_.nominal(store_.intern(rules_.promise_type), value);
    }
    return type.nullable ? or_null(out) : out;
}

} // namespace ulsp::analysis::types::detail
