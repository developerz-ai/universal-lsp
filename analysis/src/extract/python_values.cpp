#include "python_values.hpp"

#include "analysis/extract/python_arms.hpp"
#include "analysis/extract/python_names.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/quoted_types.hpp"
#include "analysis/parse/tree_walk.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "import_scopes.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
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
/// `\` at the end of a line and a parenthesis go, or a comment, behind which nobody looks. Or
/// something is given it: `(`, `,`, `=`, `:` or `[` before the name, or a word as in `[] if FAST
/// else __all__`. The tree says whether it is so.
bool may_change_list(Text source) {
    for (auto at = source.find(kList); at != Text::npos; at = source.find(kList, at)) {
        const auto before = skip_back(source, static_cast<std::uint32_t>(at), python_space);
        const auto word = before == at ? Text{} : ident_ending_at(source, before);
        at = source.find_first_not_of(" \t\r\n\\)", at + kList.size());
        if ((before != 0 && Text("(,=:[").find(source[before - 1]) != Text::npos) ||
            word == "else" || word == "or" || word == "and" ||
            (at != Text::npos && (source[at] == '.' || source[at] == '#'))) {
            return true;
        }
    }
    return false;
}

/// Functions of Python's own that read a list, or make another one of it: by the name alone, which
/// a file may give to one of its own (PythonValues::own).
bool only_reads(Text function) {
    constexpr std::array names{
        Text("all"),    Text("any"),       Text("bool"),       Text("dict"),   Text("enumerate"),
        Text("filter"), Text("frozenset"), Text("isinstance"), Text("iter"),   Text("len"),
        Text("list"),   Text("map"),       Text("max"),        Text("min"),    Text("print"),
        Text("repr"),   Text("reversed"),  Text("set"),        Text("sorted"), Text("str"),
        Text("tuple"),  Text("type"),      Text("zip")};
    return std::ranges::find(names, function) != names.end();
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
            changes_of_list(root);
        }
        walk(root);
        if (!fixed_) {
            std::ranges::move(changed_, std::back_inserter(out_));
        }
        return std::move(out_);
    }

private:
    void walk(TSNode root) {
        parse::TreeCursor cursor(root); // a module nests as deep as its expressions do
        for (bool more = ts_tree_cursor_goto_first_child(cursor.get()); more;) {
            const auto node = cursor.node();
            const bool inside = visit(node, type_of(node));
            more = inside && ts_tree_cursor_goto_first_child(cursor.get());
            while (!more && !ts_tree_cursor_goto_next_sibling(cursor.get())) {
                if (!ts_tree_cursor_goto_parent(cursor.get())) {
                    return;
                }
            }
            more = true;
        }
    }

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
        } else if (is == "if_statement" || is == "try_statement") {
            arms(node, is == "if_statement");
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

    /// Whether `node` is a statement of the module that runs once at most: in no function, class or
    /// loop.
    bool runs_once(TSNode node) const {
        if (const auto at = ts_node_start_byte(node); at >= body_.begin && at < body_.end) {
            return false;
        }
        for (auto up = parse::parent_of(node); type_of(up) != "module"; up = parse::parent_of(up)) {
            const auto is = type_of(up);
            const bool goes_on = is == "block" || is == "if_statement" || is == "elif_clause" ||
                                 is == "else_clause" || is == "try_statement" ||
                                 is == "except_clause" || is == "except_group_clause" ||
                                 is == "finally_clause" || is == "with_statement";
            if (!goes_on) {
                return false;
            }
        }
        return true;
    }

    /// The arms of an `if` or of a `try`, unless they are of no interest to any name: imports
    /// alone, which each name of has its place, or none that binds one (`if __name__ ==
    /// "__main__":`).
    void arms(TSNode node, bool on_condition) {
        std::vector<PythonValue> found;
        bool binds = false;
        bool more = false; // than imports
        const auto add = [&](Text label, TSNode body) {
            if (type_of(body) != "block") {
                return;
            }
            for (const TSNode each : parse::named_children(body)) {
                const auto is = type_of(each);
                const bool import = is == "import_statement" || is == "import_from_statement";
                const bool assigns = is == "expression_statement" &&
                                     type_of(ts_node_named_child(each, 0)).ends_with("assignment");
                const bool none = is == "expression_statement" || is == "comment" ||
                                  is == "pass_statement" || is == "raise_statement";
                binds = binds || assigns || !none;
                more = more || !(import || is == "comment" || is == "pass_statement");
            }
            found.push_back({label, body, kArm});
        };
        add(on_condition ? kIfArm : kTryArm, field(node, on_condition ? "consequence" : "body"));
        for (const TSNode each : parse::named_children(node)) {
            const auto is = type_of(each);
            if (is == "elif_clause") {
                add(kElseArm, field(each, "consequence"));
            } else if (is == "else_clause") {
                add(kElseArm, field(each, "body"));
            } else if (is.starts_with("except")) {
                if (type_of(ts_node_child(each, 1)).starts_with('*')) {
                    return; // `except* OSError:`, of which several may run
                }
                for (const TSNode part : parse::named_children(each)) {
                    add(kExceptArm, part); // but what it catches
                }
            }
        }
        if (binds && more && runs_once(node)) {
            std::ranges::move(found, std::back_inserter(out_));
        }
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
    /// `add = __all__.append`. Three of a list's methods change nothing. `fill(__all__)`, `names =
    /// __all__` and `[__all__]` leave that to whoever has it from there.
    void changes_of_list(TSNode root) {
        const auto of_list = [&](TSNode node) {
            const auto is = type_of(node);
            if (is == "attribute") {
                const auto method = parse::node_text(field(node, "attribute"), source_);
                if (method != "copy" && method != "count" && method != "index") {
                    more_of_list(field(node, "object"));
                }
            } else if (is == "call") {
                const auto before = static_cast<std::ptrdiff_t>(changed_.size());
                any_of(field(node, "arguments"));
                if (std::ssize(changed_) != before && reads_list(field(node, "function"), root)) {
                    changed_.erase(changed_.begin() + before, changed_.end());
                }
            } else if (is == "assignment") {
                more_of_list(field(node, "right"));
            } else if (is == "named_expression" || is == "default_parameter" ||
                       is == "keyword_argument" || is == "pair") {
                more_of_list(field(node, "value"));
            } else if (is == "list" || is == "tuple" || is == "expression_list") {
                any_of(node);
            }
            return true;
        };
        parse::walk_tree(root, of_list, [] {});
    }

    /// `len(__all__)`, `", ".join(__all__)`
    bool reads_list(TSNode function, TSNode root) {
        if (type_of(function) == "attribute") {
            return type_of(field(function, "object")).ends_with("string") &&
                   parse::node_text(field(function, "attribute"), source_) == "join";
        }
        const auto name = parse::node_text(function, source_);
        if (!only_reads(name)) {
            return false;
        }
        const auto [known, fresh] = own_.try_emplace(name, false); // each costs a walk
        if (fresh) {
            known->second = own(name, root);
        }
        return !known->second;
    }

    /// Whether the file may have a `name` of its own: it stands where something else than a use
    /// does, a definition, an import, a parameter, or a star brings names that are not known here.
    bool own(Text name, TSNode root) const {
        bool found = false;
        const auto look = [&](TSNode node) {
            const auto is = type_of(node);
            if (is == "identifier" && parse::node_text(node, source_) == name) {
                const auto around = type_of(parse::parent_of(node));
                found = found || (around != "call" && around != "argument_list" &&
                                  around != "attribute" && around != "keyword_argument");
            }
            found = found || is == "wildcard_import";
            return !found;
        };
        parse::walk_tree(root, look, [] {});
        return found;
    }

    void any_of(TSNode names) {
        for (const TSNode each : parse::named_children(names)) {
            more_of_list(each);
        }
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
        fixed_ = is == "tuple";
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

    /// `value` may be the list itself: `(__all__)`, `__all__ if FAST else []`, `__all__ or []`.
    void more_of_list(TSNode value) {
        parts_.assign(1, value);
        while (!parts_.empty()) {
            const auto part = parts_.back();
            const auto is = type_of(part);
            parts_.pop_back();
            if (is == "parenthesized_expression" || is == "conditional_expression" ||
                is == "boolean_operator") {
                std::ranges::copy(parse::named_children(part), std::back_inserter(parts_));
            } else if (is == "identifier" && parse::node_text(part, source_) == kList) {
                changed_.push_back({kGivenValue, part});
            }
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
    std::vector<PythonValue> changed_; // where more than one plain list is made of `__all__`
    std::vector<TSNode> parts_;        // of more_of_list(): what is left to look at
    std::map<Text, bool> own_;         // of only_reads(): own()
    bool fixed_ = false;               // it is a tuple, which nobody changes
    const void* skipped_ = nullptr;    // the last body that says nothing of the module
    Span body_;                        // the last one that may, in no other
    std::uint32_t parameters_end_ = 0; // of the last function's
    bool global_ = false;              // `body_` says so
    bool in_values_;                   // `if (run := first()):`, somewhere in the file
};

/// Whether a value read stands as one does in an annotation: `Till | None`, `Optional[Till]`,
/// `[Till, int]`, `Till.Kind`, `x: m.Till`, `-> m.Till`, `"m.Till"`. The text says no of nearly
/// each, and a parent costs a walk down the tree: 1.3 % of a first index of Django. Not told behind
/// a comment.
bool read_as_a_type(Text source, TSNode name) {
    constexpr int most = 8; // names before the one: a longer path is no annotation
    auto before = skip_back(source, ts_node_start_byte(name), python_space);
    const bool behind = before != 0 && source[before - 1] == '.';
    for (int i = 0; i < most && before != 0 && source[before - 1] == '.'; ++i) {
        const auto end = skip_back(source, before - 1, python_space);
        before = skip_back(source, skip_back(source, end, ident), python_space);
    }
    const auto after = skip_fwd(source, ts_node_end_byte(name), python_space);
    const char last = before == 0 ? '\0' : source[before - 1];
    const char next = after < source.size() ? source[after] : '\0';
    return last == '|' || next == '|' || (behind && Text(":>\"'").find(last) != Text::npos) ||
           (Text("[,:>\"'").find(last) != Text::npos && Text("],.[\"'").find(next) != Text::npos);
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
            const bool late = postponed || is == "type_alias_statement" ||
                              (is == "assignment" && parse::QuotedTypes::made(around, source));
            return !typed ? std::uint8_t{0} : late ? kReadLate : kReadThere;
        }
        around = parse::parent_of(around);
    }
    return 0;
}

} // namespace ulsp::analysis::extract::detail
