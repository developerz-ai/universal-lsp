#include "cpp_access.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <optional>

namespace ulsp::analysis::extract::detail {
namespace {

constexpr std::string_view kSpace = " \t\r\n";

bool word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

/// `rest` goes on with a `:`, and not with `::`.
bool colon(std::string_view rest) {
    rest.remove_prefix(std::min(rest.find_first_not_of(kSpace), rest.size()));
    return rest.starts_with(':') && !rest.starts_with("::");
}

/// What the word at `begin` says of the members after it: `private:`, Qt's
/// `private slots:` and `signals:`, which are public. Told from the text: in front of it
/// a macro the grammar has no place for can make any node of it.
std::optional<Visibility> section(std::string_view source, std::uint32_t begin, std::uint32_t end) {
    const auto word = source.substr(begin, end - begin);
    const auto rest = source.substr(end);
    if (word == "signals" || word == "Q_SIGNALS") {
        // First of its line: `int signals : 3;` is a field.
        const auto before = source.substr(0, begin).find_last_not_of(" \t");
        const bool first = before == std::string_view::npos || source[before] == '\n';
        return first && colon(rest) ? std::optional(Visibility::public_) : std::nullopt;
    }
    const auto says = word == "private"     ? Visibility::private_
                      : word == "protected" ? Visibility::protected_
                      : word == "public"    ? Visibility::public_
                                            : Visibility::unspecified;
    if (says == Visibility::unspecified) {
        return std::nullopt;
    }
    auto after = std::min(rest.find_first_not_of(kSpace), rest.size());
    while (after < rest.size() && word_char(rest[after])) {
        ++after;
    }
    return colon(rest.substr(after)) ? std::optional(says) : std::nullopt;
}

/// Nothing in it says anything of the members beside it.
bool closed(std::string_view type) {
    return type == "field_declaration_list" || type == "compound_statement" ||
           type == "enumerator_list" || type == "parameter_list" || type == "comment" ||
           type == "string_literal" || type == "raw_string_literal";
}

} // namespace

CppAccess::Sections CppAccess::read(TSNode body) const {
    const std::string_view holder = ts_node_type(parse::parent_of(body));
    Sections out{{ts_node_start_byte(body),
                  holder == "class_specifier" ? Visibility::private_ : Visibility::public_}};
    std::vector<TSNode> open{body};
    while (!open.empty()) {
        const TSNode part = open.back();
        open.pop_back();
        for (const TSNode child : parse::children(part)) {
            if (ts_node_child_count(child) != 0) {
                if (!closed(ts_node_type(child))) {
                    open.push_back(child); // `#if X`, `private:`, `#endif`
                }
            } else if (const auto says =
                           section(source_, ts_node_start_byte(child), ts_node_end_byte(child))) {
                out.emplace_back(ts_node_start_byte(child), *says);
            }
        }
    }
    std::ranges::sort(out);
    return out;
}

TSNode CppAccess::body_around(TSNode member) {
    std::vector<const void*> passed;
    TSNode body{};
    for (auto up = parse::parent_of(member); !ts_node_is_null(up); up = parse::parent_of(up)) {
        if (const auto known = around_.find(up.id); known != around_.end()) {
            body = known->second;
            break;
        }
        passed.push_back(up.id);
        const std::string_view type = ts_node_type(up);
        if (type == "field_declaration_list") {
            body = up;
            break;
        }
        if (type == "enumerator_list" || type == "compound_statement" ||
            type == "friend_declaration") {
            break; // an enum's name, a function's local, another class's function
        }
    }
    for (const void* node : passed) {
        around_.emplace(node, body);
    }
    return body;
}

Visibility CppAccess::of(TSNode member) {
    const TSNode body = body_around(member);
    if (ts_node_is_null(body)) {
        return Visibility::unspecified;
    }
    const auto [known, fresh] = bodies_.try_emplace(body.id);
    if (fresh) {
        known->second = read(body);
    }
    const auto after = std::ranges::upper_bound(known->second, ts_node_start_byte(member), {},
                                                &Sections::value_type::first);
    return std::prev(after)->second;
}

} // namespace ulsp::analysis::extract::detail
