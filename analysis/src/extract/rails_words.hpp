// How a Rails routes file says what it says: a call's arguments and options,
// and the words in them that are known without running it (rails_routes.cpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RAILS_WORDS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RAILS_WORDS_HPP

#include "analysis/parse/children.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "def_attributes.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// A controller or module only running the line names (`controller: pick()`):
/// what it serves is not known. No class name holds it.
inline constexpr std::string_view kUnread = "?";

/// The named children of `node`, in order: one cursor walk, not a search from
/// the first child for each.
inline std::vector<TSNode> named_list(TSNode node) {
    std::vector<TSNode> out;
    parse::TreeCursor cursor(node);
    for (bool more = ts_tree_cursor_goto_first_child(cursor.get()); more;
         more = ts_tree_cursor_goto_next_sibling(cursor.get())) {
        if (const auto child = cursor.node(); ts_node_is_named(child)) {
            out.push_back(child);
        }
    }
    return out;
}

/// The words of one routes file, read from its tree.
class RailsWords {
public:
    explicit RailsWords(std::string_view source) : source_(source) {}

protected:
    static std::string_view type(TSNode node) { return ts_node_type(node); }

    static TSNode field(TSNode node, std::string_view name) {
        return ts_node_child_by_field_name(node, name.data(),
                                           static_cast<std::uint32_t>(name.size()));
    }

    std::string_view text(TSNode node) const {
        return ts_node_is_null(node) ? std::string_view{} : parse::node_text(node, source_);
    }

    /// `"a#{b}"`: what it says is known when it runs. `'a#{b}'` says `a#{b}`.
    static bool interpolated(TSNode string) {
        const auto parts = named_list(string);
        return std::ranges::any_of(parts, [](TSNode n) { return type(n) == "interpolation"; });
    }

    /// `:users`, `"users"`; nullopt for what only running it tells.
    std::optional<std::string> word(TSNode node) const {
        if (ts_node_is_null(node)) {
            return std::nullopt;
        }
        if (type(node) == "simple_symbol") {
            return std::string(text(node).substr(1));
        }
        if (type(node) == "string" && !interpolated(node)) {
            return std::string(unquote(text(node)));
        }
        return std::nullopt;
    }

    /// `:show`, `[:index, "show"]`, `%i[index show]`, `[]`; nullopt for a list
    /// only running it says (`ACTIONS`, `[:index, more]`) and for none given.
    std::optional<std::vector<std::string>> words(TSNode list) const {
        if (auto one = word(list)) {
            return std::vector{std::move(*one)};
        }
        if (ts_node_is_null(list) || (type(list) != "array" && type(list) != "symbol_array" &&
                                      type(list) != "string_array")) {
            return std::nullopt;
        }
        std::vector<std::string> out;
        for (const auto item : named_list(list)) {
            if (auto each = word(item)) {
                out.push_back(std::move(*each));
            } else if (type(item).starts_with("bare_") && !interpolated(item)) { // `%i[index]`
                out.emplace_back(text(item));
            } else if (!ts_node_is_extra(item)) { // a comment says none
                return std::nullopt;
            }
        }
        return out;
    }

    /// A call's arguments: the plain ones, and the options.
    struct Arguments {
        std::vector<TSNode> plain;
        std::vector<std::pair<TSNode, TSNode>> pairs;
    };

    Arguments arguments(TSNode call) const {
        Arguments out;
        const auto list = field(call, "arguments");
        for (const TSNode node : parse::named_children(list)) {
            if (ts_node_is_extra(node)) {
                continue; // a comment between them is no argument
            }
            if (type(node) == "pair") {
                out.pairs.emplace_back(field(node, "key"), field(node, "value"));
            } else {
                out.plain.push_back(node);
            }
        }
        return out;
    }

    TSNode option(const Arguments& args, std::string_view name) const {
        for (const auto& [key, value] : args.pairs) {
            auto spelled = text(key);
            if (spelled.starts_with(':')) {
                spelled.remove_prefix(1);
            }
            if (spelled == name && type(key) != "string") {
                return value;
            }
        }
        return {};
    }

    /// An option's word: kUnread when it is given but only running it says
    /// which, nullopt when it is not given.
    std::optional<std::string> given(const Arguments& args, std::string_view name) const {
        const auto value = option(args, name);
        if (ts_node_is_null(value)) {
            return std::nullopt;
        }
        return word(value).value_or(std::string(kUnread));
    }

    static std::string under(const std::string& module, const std::string& name) {
        return module.empty() || name.empty() ? module + name : module + "/" + name;
    }

    std::string_view source_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RAILS_WORDS_HPP
