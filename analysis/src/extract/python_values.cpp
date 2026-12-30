#include "python_values.hpp"

#include "analysis/extract/python_names.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/tree_walk.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "import_scopes.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

using parse::field;
using parse::type_of;

constexpr Text kList = "__all__";

/// Whether a method of `__all__` may stand in `source`: a dot behind the name, as far as blanks, a
/// `\` at the end of a line and a parenthesis go, or a comment, behind which nobody looks. The tree
/// says whether it is one.
bool may_change_list(Text source) {
    for (auto at = source.find(kList); at != Text::npos; at = source.find(kList, at)) {
        at = source.find_first_not_of(" \t\r\n\\)", at + kList.size());
        if (at == Text::npos) {
            return false;
        }
        if (source[at] == '.' || source[at] == '#') {
            return true;
        }
    }
    return false;
}

/// `"run"` or `'run'`.
bool one_name(Text text) {
    const auto plain = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_';
    };
    return text.size() >= 2 && (text.front() == '"' || text.front() == '\'') &&
           text.back() == text.front() &&
           std::ranges::all_of(text.substr(1, text.size() - 2), plain);
}

class PythonValues {
public:
    explicit PythonValues(Text source)
        : source_(source), declarations_(source), in_values_(source.find(":=") != Text::npos) {}

    std::vector<PythonValue> read(TSNode root) {
        if (may_change_list(source_)) {
            methods_of_list(root);
        }
        parse::TreeCursor cursor(root); // a module nests as deep as its expressions do
        for (bool more = ts_tree_cursor_goto_first_child(cursor.get()); more;) {
            const auto node = cursor.node();
            const bool inside = visit(node, type_of(node));
            more = inside && ts_tree_cursor_goto_first_child(cursor.get());
            while (!more && !ts_tree_cursor_goto_next_sibling(cursor.get())) {
                if (!ts_tree_cursor_goto_parent(cursor.get())) {
                    return std::move(out_);
                }
            }
            more = true;
        }
        return std::move(out_);
    }

private:
    /// Whether what is in `node` may bind a name of the module.
    bool visit(TSNode node, Text is) {
        if (node.id == skipped_) {
            return false;
        }
        if (is == "function_definition" || is == "class_definition") {
            enter(field(node, "body"));
        } else if (is == "parameters") {
            parameters_end_ = ts_node_end_byte(node);
        } else if (is == "expression_statement") {
            statement(ts_node_named_child(node, 0), type_of(parse::parent_of(node)) == "module");
        } else if (is == "assignment") {
            assignment(node);
        } else if (is == "for_statement" || is == "augmented_assignment") {
            give(field(node, "left"));
        } else if (is == "named_expression") {
            give(field(node, "name"));
        } else if (is == "as_pattern_target" || is == "delete_statement") {
            each_of(node);
        } else if (is == "future_import_statement") {
            for (const TSNode each : parse::named_children(node)) {
                if (parse::node_text(each, source_).starts_with("annotations")) {
                    out_.push_back({kPostponed, each});
                }
            }
        } else if (is == "pattern_list" || is == "tuple_pattern" || is == "list_pattern") {
            // Python 2 takes a parameter apart: `def total((shape, limit)):`.
            if (ts_node_start_byte(node) >= parameters_end_) {
                each_in(node);
            }
        }
        if (is == "call" || is == "dictionary" || is == "list" || is == "string") {
            return in_values_; // a module of tables is one large list
        }
        return is != "lambda" && is != "for_in_clause"; // whose names are their own
    }

    /// The body of a function or a class: its names are its own, but by `global`, and it can only
    /// change the list.
    void enter(TSNode body) {
        if (ts_node_is_null(body) || ts_node_start_byte(body) < body_.end) {
            return;
        }
        const auto text = parse::node_text(body, source_);
        global_ = text.find("global ") != Text::npos;
        if (global_ || text.find(kList) != Text::npos) {
            body_ = {.begin = ts_node_start_byte(body), .end = ts_node_end_byte(body)};
        } else {
            skipped_ = body.id;
        }
    }

    /// `__all__.append(..)`, wherever it stands: a statement, a value, in a `lambda`; and
    /// `add = __all__.append`. Three of a list's methods change nothing.
    void methods_of_list(TSNode root) {
        const auto of_list = [&](TSNode node) {
            if (type_of(node) == "attribute") {
                const auto method = parse::node_text(field(node, "attribute"), source_);
                if (method != "copy" && method != "count" && method != "index") {
                    more_of_list(field(node, "object"));
                }
            }
            return true;
        };
        parse::walk_tree(root, of_list, [] {});
    }

    /// What an assignment that is a statement does. `top`: it is one of the module's own.
    void statement(TSNode does, bool top) {
        const auto left = field(does, "left");
        if (type_of(does) != "assignment" || type_of(left) != "identifier") {
            return;
        }
        const auto right = field(does, "right");
        if (!top) {
            if (!ts_node_is_null(right) && parse::node_text(right, source_) != "None") {
                give(left);
            }
        } else if (ts_node_is_null(right)) {
            out_.push_back({kOnlyTyped, left});
        } else if (parse::node_text(left, source_) == kList) {
            listed(left, right);
        } // else it is a definition
    }

    void assignment(TSNode node) {
        if (const auto next = field(node, "right"); type_of(next) == "assignment") {
            give(field(next, "left")); // `first = run = ..`
        }
        if (const auto left = field(node, "left"); type_of(left) == "subscript") {
            give(left);
        }
    }

    /// `__all__ = ["run", "open"]`
    void listed(TSNode list, TSNode names) {
        const auto is = type_of(names);
        bool plain = is == "list" || is == "tuple";
        if (plain) {
            for (const TSNode each : parse::named_children(names)) {
                const auto what = type_of(each);
                if (what == "string") {
                    for (const TSNode part : parse::named_children(each)) {
                        if (type_of(part) == "string_content") {
                            out_.push_back({kListedName, part});
                        }
                    }
                }
                plain = plain && (what == "comment" || one_name(parse::node_text(each, source_)));
            }
        }
        if (!plain) {
            out_.push_back({kGivenValue, list});
        }
    }

    void more_of_list(TSNode name) {
        while (type_of(name) == "parenthesized_expression") {
            name = ts_node_named_child(name, 0);
        }
        if (type_of(name) == "identifier" && parse::node_text(name, source_) == kList) {
            out_.push_back({kGivenValue, name});
        }
    }

    /// `as (first, second)`, `del first, second`, `del (first)`
    void each_of(TSNode node) {
        for (const TSNode child : parse::named_children(node)) {
            const auto is = type_of(child);
            if (is == "tuple" || is == "list" || is == "expression_list" ||
                is == "parenthesized_expression") {
                each_in(child);
            } else {
                give(child);
            }
        }
    }

    void each_in(TSNode node) {
        for (const TSNode child : parse::named_children(node)) {
            give(type_of(child) == "list_splat_pattern" ? ts_node_named_child(child, 0) : child);
        }
    }

    void give(TSNode name) {
        if (type_of(name) == "subscript") { // `__all__[1:] = ..`, `del __all__[0]`
            more_of_list(field(name, "value"));
        }
        if (type_of(name) != "identifier") {
            return;
        }
        const auto called = parse::node_text(name, source_);
        const auto at = ts_node_start_byte(name);
        if (called == kList || at < body_.begin || at >= body_.end) {
            out_.push_back({kGivenValue, name});
        } else if (global_ && visible_span(name, "python", declarations_, called).end == 0) {
            out_.push_back({kGivenLater, name});
        }
    }

    Text source_;
    PythonDeclarations declarations_;
    std::vector<PythonValue> out_;
    const void* skipped_ = nullptr;    // the last body that says nothing of the module
    Span body_;                        // the last one that may, in no other
    std::uint32_t parameters_end_ = 0; // of the last function's
    bool global_ = false;              // `body_` says so
    bool in_values_;                   // `if (run := first()):`, somewhere in the file
};

/// Whether a value read stands as one does in an annotation: `Till | None`, `Optional[Till]`,
/// `[Till, int]`, `Till.Kind`, `x: m.Till`, `-> m.Till`. The text says no of nearly each, and a
/// parent costs a walk down the tree: 1.3 % of a first index of Django. Not told behind a comment.
bool read_as_a_type(Text source, TSNode name) {
    constexpr int most = 8; // names before the one: a longer path is no annotation
    auto before = skip_back(source, ts_node_start_byte(name), space);
    const bool behind = before != 0 && source[before - 1] == '.';
    for (int i = 0; i < most && before != 0 && source[before - 1] == '.'; ++i) {
        const auto end = skip_back(source, before - 1, space);
        before = skip_back(source, skip_back(source, end, ident), space);
    }
    const auto after = skip_fwd(source, ts_node_end_byte(name), space);
    const char last = before == 0 ? '\0' : source[before - 1];
    const char next = after < source.size() ? source[after] : '\0';
    return last == '|' || next == '|' || (behind && (last == ':' || last == '>')) ||
           (Text("[,:>").find(last) != Text::npos && Text("],.[").find(next) != Text::npos);
}

} // namespace

std::vector<PythonValue> python_values(TSNode root, std::string_view source) {
    return PythonValues(source).read(root);
}

std::uint8_t in_annotation(std::string_view source, TSNode name, RefContext context,
                           bool postponed) {
    if (context != RefContext::type && !read_as_a_type(source, name)) {
        return 0;
    }
    constexpr int most = 32; // nodes up: a sum of a thousand names is no annotation
    bool typed = false;
    auto around = parse::parent_of(name);
    for (int up = 0; up < most; ++up) {
        const auto is = type_of(around);
        typed = typed || is == "type";
        // `list[Till]`, `Till | None`, `typing.Optional[Till]`, `Callable[[Till], None]`
        if (is != "type" && is != "generic_type" && is != "type_parameter" &&
            is != "binary_operator" && is != "subscript" && is != "attribute" && is != "list" &&
            is != "parenthesized_expression") {
            const bool late = postponed || is == "type_alias_statement";
            return !typed ? std::uint8_t{0} : late ? kReadLate : kReadThere;
        }
        around = parse::parent_of(around);
    }
    return 0;
}

} // namespace ulsp::analysis::extract::detail
