#include "edit/include_guards.hpp"

#include "analysis/parse/parser_pool.hpp"
#include "edit/python_statement.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace ulsp::edit::detail {

std::string_view from_token(std::string_view text) {
    while (!text.empty()) {
        const bool block = text.starts_with("/*");
        if (block || text.starts_with("//")) {
            const std::string_view close = block ? "*/" : "\n";
            const auto end = text.find(close, 2);
            text.remove_prefix(end == std::string_view::npos ? text.size() : end + close.size());
        } else if (std::string_view(" \t\r\n\\").find(text.front()) != std::string_view::npos) {
            text.remove_prefix(1);
        } else {
            break;
        }
    }
    return text;
}

namespace {

/// Whether byte `at` of `text`, which `root` is of, is on a line that begins with a `#`, or on one
/// that such a line goes on in. A comment is a blank there, one of several lines too.
bool is_in_directive(TSNode root, std::string_view text, std::size_t at) {
    auto begin = text.rfind('\n', at) + 1; // npos + 1 is 0
    while (begin != 0) {
        const auto first = static_cast<std::uint32_t>(begin);
        const auto node = ts_node_descendant_for_byte_range(root, first, first + 1);
        const auto before = text.substr(0, begin);
        if (!ts_node_is_null(node) && ts_node_start_byte(node) < first &&
            std::string_view(ts_node_type(node)) == "comment") {
            begin = text.rfind('\n', ts_node_start_byte(node)) + 1;
        } else if (before.ends_with("\\\n") || before.ends_with("\\\r\n")) {
            begin = text.rfind('\n', begin - 2) + 1;
        } else {
            break;
        }
    }
    return from_token(text.substr(begin)).starts_with('#');
}

/// Whether byte `at` of what `root` is of is code: a line of a raw string may begin with a `#`.
bool is_code(TSNode root, std::uint32_t at) {
    for (auto node = ts_node_descendant_for_byte_range(root, at, at + 1); !ts_node_is_null(node);
         node = ts_node_parent(node)) {
        const std::string_view type = ts_node_type(node);
        if (type == "comment" || type == "raw_string_literal") {
            return false;
        }
    }
    return true;
}

} // namespace

void IncludeGuards::read() {
    is_read_ = true;
    constexpr std::string_view word = "__has_include";
    std::vector<std::pair<std::uint32_t, IncludeGuard>> asked; // where the word stands
    for (auto at = text_.find(word); at != std::string_view::npos; at = text_.find(word, at + 1)) {
        if (at != 0 && name_char(text_[at - 1])) {
            continue; // `my__has_include`: a macro of somebody's
        }
        auto rest = from_token(text_.substr(at + word.size()));
        rest = from_token(rest.substr(rest.starts_with('(') ? 1 : 0));
        if (rest.empty() || (rest.front() != '"' && rest.front() != '<')) {
            continue; // `__has_include_next(<till.h>)`, or what a macro says
        }
        const bool angled = rest.front() == '<';
        const auto end = rest.find_first_of(angled ? ">\n" : "\"\n", 1);
        if (end != std::string_view::npos && rest[end] != '\n') {
            asked.emplace_back(
                static_cast<std::uint32_t>(at),
                IncludeGuard{rest.substr(1, end - 1), angled,
                             static_cast<std::uint32_t>(text_.size() - rest.size() + 1)});
        }
    }
    const auto* language = asked.empty() ? nullptr : layouts_.languages.find(facts_.language);
    if (language == nullptr) { // most files ask for nothing
        return;
    }
    const auto tree = analysis::parse::parse({language->ts_language(), text_, nullptr, {}}, {});
    for (const auto& [at, guard] : asked) {
        const auto root = tree ? ts_tree_root_node(tree.value().get()) : TSNode{};
        if (!tree || !is_code(root, at) || !is_in_directive(root, text_, at)) {
            continue;
        }
        const auto lead = Leads::lead(layouts_.before,
                                      {.language = facts_.language,
                                       .importer = importer_,
                                       .spec = guard.spec,
                                       .taken = {},
                                       .angled = guard.angled,
                                       .facts = &facts_},
                                      ImportStyle::include, !guard.angled);
        if (lead.files.size() == 1) {
            by_target_[lead.files.front()].push_back(guard);
        } else if (!lead.at.empty()) {
            by_target_[lead.at].push_back(guard);
        }
    }
}

const std::vector<IncludeGuard>& IncludeGuards::to(std::string_view target) {
    static const std::vector<IncludeGuard> none;
    if (!is_read_) {
        read();
    }
    const auto found = by_target_.find(target);
    return found == by_target_.end() ? none : found->second;
}

} // namespace ulsp::edit::detail
