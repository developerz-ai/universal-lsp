#include "lua_handed.hpp"

#include "analysis/extract/rules.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

/// What is read at `at` is given to its own name: `open = open`, `Till.open = open`.
bool keeps_its_name(std::string_view source, Span at) {
    const auto equals = skip_back(source, at.begin, space);
    if (equals == 0 || source[equals - 1] != '=') {
        return false;
    }
    auto before = source.substr(0, skip_back(source, equals - 1, space));
    const auto name = source.substr(at.begin, at.end - at.begin);
    if (!before.ends_with(name)) {
        return false;
    }
    before.remove_suffix(name.size());
    return before.empty() || !ident(before.back());
}

TSNode first_of(TSNode node) {
    return ts_node_is_null(node) ? node : ts_node_named_child(node, 0);
}

/// `Kit` of `Kit` and of `setmetatable(Kit, {})`, which gives back what it is given.
TSNode table_in(TSNode value, std::string_view source) {
    const bool sets = parse::type_of(value) == "function_call" &&
                      parse::node_text(parse::field(value, "name"), source) == "setmetatable";
    return sets ? first_of(parse::field(value, "arguments")) : value;
}

/// `value`, or the `setmetatable(value, {})` that it is the table of.
TSNode with_metatable(TSNode value, std::string_view source) {
    const TSNode call = parse::parent_of(parse::parent_of(value));
    const bool its =
        parse::type_of(call) == "function_call" && ts_node_eq(table_in(call, source), value);
    return its ? call : value;
}

/// What stands in `list` in the place that `one` has in the list `of`: `b` of `a, b = 1, 2` for
/// the 2. Null where there is nothing.
TSNode beside(TSNode one, TSNode of, TSNode list) {
    const auto items = [](TSNode in) {
        std::vector<TSNode> out;
        auto parts = parse::named_children(in);
        for (auto it = parts.begin(); it != parts.end(); ++it) {
            const char* const as = it.field(); // else a comment, or what is said of a name
            if (as != nullptr &&
                (std::string_view(as) == "name" || std::string_view(as) == "value")) {
                out.push_back(*it);
            }
        }
        return out;
    };
    const auto here = items(of);
    const auto at = std::ranges::find_if(here, [&](TSNode item) { return ts_node_eq(item, one); });
    const auto there = items(list);
    const auto place = static_cast<std::size_t>(at - here.begin());
    return at != here.end() && place < there.size() ? there[place] : TSNode{};
}

/// What a file says of the variable of its own that is called so.
struct Variable {
    std::size_t values = 0; // how many places give it one
    bool nearer = false;    // another variable has the name in a part of the file
};

/// Whether `value` is another one than `name` has already: not `Kit or {}`.
bool another_value(TSNode value, std::string_view name, std::string_view source) {
    const bool kept = parse::type_of(value) == "binary_expression" &&
                      parse::type_of(ts_node_child(value, 1)) == "or"; // no `Kit and {}`
    const auto first = kept ? first_of(value) : table_in(value, source);
    return ts_node_is_null(first) || parse::node_text(first, source) != name;
}

/// Adds what `node`, one of the places that name it, says of it.
void add_place(Variable& out, TSNode node, TSNode root, std::string_view source) {
    const TSNode list = parse::parent_of(node);
    const auto around = parse::type_of(list);
    if (around == "parameters" || around == "parameter" || around == "for_numeric_clause") {
        out.nearer = true;
        return;
    }
    if (around != "function_declaration" && around != "variable_list") {
        return; // it is read
    }
    TSNode statement = around == "variable_list" ? parse::parent_of(list) : list;
    const TSNode set = statement;
    const bool sets = parse::type_of(set) == "assignment_statement";
    if (sets && parse::type_of(parse::parent_of(set)) == "variable_declaration") {
        statement = parse::parent_of(set);
    }
    // `local Kit`, `local function Kit()`, `for _, Kit in ..`
    const bool declares = around == "function_declaration"
                              ? parse::type_of(ts_node_child(list, 0)) == "local"
                              : parse::type_of(statement) != "assignment_statement";
    if (declares && !ts_node_eq(parse::parent_of(statement), root)) {
        out.nearer = true;
        return;
    }
    if (sets) { // the one that it is declared with counts as it is: `local Kit = Kit or {}`
        const TSNode value = beside(node, list, parse::last_named_child(set));
        const bool none = parse::type_of(value) == "nil";
        // In a function `Kit = nil` is for later.
        const bool given = declares ? !none
                           : none   ? ts_node_eq(parse::parent_of(set), root)
                                    : another_value(value, parse::node_text(node, source), source);
        out.values += given ? 1U : 0U;
    } else if (around == "function_declaration") {
        ++out.values;
    }
}

Variable variable(TSNode root, std::string_view name, std::string_view source) {
    Variable out;
    for (auto at = source.find(name); at != std::string_view::npos;
         at = source.find(name, at + name.size())) {
        const auto end = at + name.size();
        const auto part = [&](std::size_t i) { return ident(source[i]) || source[i] == '.'; };
        if ((at != 0 && part(at - 1)) || (end < source.size() && part(end))) {
            continue; // `Kit.near`, `shop.Kit`
        }
        const TSNode node = ts_node_named_descendant_for_byte_range(
            root, static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(end));
        if (parse::type_of(node) == "identifier") {
            add_place(out, node, root, source);
        }
    }
    return out;
}

/// The first that `statement` returns, `Kit` of `return Kit, 1`; null where that is nothing.
TSNode given_back(TSNode statement) {
    for (const TSNode list : parse::named_children(statement)) {
        if (parse::type_of(list) == "expression_list") {
            return first_of(list);
        }
    }
    return {};
}

/// Not of `nil`, `false` and `{}`: what is asked of such a one is there in no other table either.
bool may_have_members(TSNode value) {
    const auto type = parse::type_of(value);
    return !type.empty() && type != "nil" && type != "false" && type != "true" &&
           type != "number" && type != "string" &&
           (type != "table_constructor" || ts_node_named_child_count(value) != 0);
}

/// The tables that a file gives to who requires it, and what it puts there.
class Handed {
public:
    /// `name`: of the variable that it ends with returning, if any (NamespaceAliases).
    Handed(TSNode root, std::string_view name, std::string_view source)
        : root_(root), name_(name), source_(source),
          nearer_(!name.empty() && variable(root, name, source).nearer) {}

    /// Whether `value`, which is read in the file, is given to that table: `{ open = open }`,
    /// `Till.open = open`.
    bool has(Span value) const {
        const TSNode node = ts_node_named_descendant_for_byte_range(root_, value.begin, value.end);
        const TSNode around = parse::parent_of(node);
        if (parse::type_of(around) == "field") {
            return is_it(parse::parent_of(around));
        }
        const TSNode statement = parse::parent_of(around);
        if (parse::type_of(statement) != "assignment_statement") {
            return false;
        }
        const TSNode to = beside(node, around, ts_node_named_child(statement, 0));
        return parse::type_of(to) == "dot_index_expression" &&
               parse::node_text(parse::field(to, "field"), source_) ==
                   parse::node_text(node, source_) &&
               named(parse::field(to, "table"), statement);
    }

    /// From where a statement of the file's own makes that table its environment, `_ENV = kit`,
    /// `local _ENV = {}`, to where one makes another. One in a function or a `do` is for what
    /// stands in there. From kNone: nowhere.
    Span environment() const {
        constexpr std::string_view kEnvironment = "_ENV";
        Span out{kNone, kNone};
        if (name_.empty() || source_.find(kEnvironment) == std::string_view::npos) {
            return out;
        }
        for (const TSNode statement : parse::named_children(root_)) {
            const TSNode sets = parse::type_of(statement) == "variable_declaration"
                                    ? ts_node_named_child(statement, 0)
                                    : statement;
            if (parse::type_of(sets) != "assignment_statement") {
                continue;
            }
            const TSNode names = ts_node_named_child(sets, 0);
            for (const TSNode to : parse::named_children(names)) {
                if (parse::node_text(to, source_) != kEnvironment) {
                    continue;
                }
                const TSNode from = beside(to, names, parse::last_named_child(sets));
                const bool its = name_ == kEnvironment ||
                                 parse::node_text(table_in(from, source_), source_) == name_;
                if (its && out.begin == kNone) {
                    out.begin = ts_node_start_byte(statement);
                } else if (!its && out.begin != kNone) {
                    out.end = ts_node_start_byte(statement);
                    return out;
                }
            }
        }
        return out;
    }

    /// Whether what Lua 5.1's `module(...)` makes is what `require` gives: a file that returns
    /// something says so itself.
    bool is_module() const {
        return name_ == "_M" ||
               std::ranges::none_of(parse::named_children(root_), [](TSNode statement) {
                   return parse::type_of(statement) == "return_statement";
               });
    }

private:
    /// Whether the constructor `table` is what the file returns, or what it gives to the variable
    /// that it does.
    bool is_it(TSNode table) const {
        const TSNode value = with_metatable(table, source_);
        const TSNode list = parse::parent_of(value);
        const TSNode statement = parse::parent_of(list);
        if (parse::type_of(statement) == "return_statement") {
            return ts_node_eq(ts_node_named_child(list, 0), value) &&
                   ts_node_eq(parse::parent_of(statement), root_);
        }
        return parse::type_of(statement) == "assignment_statement" &&
               named(beside(value, list, ts_node_named_child(statement, 0)), statement);
    }

    /// Whether `to`, in `statement`, is the variable that is returned, and no nearer one so named.
    bool named(TSNode to, TSNode statement) const {
        if (name_.empty() || parse::type_of(to) != "identifier" ||
            parse::node_text(to, source_) != name_) {
            return false;
        }
        const TSNode around = parse::parent_of(statement);
        const bool declares = parse::type_of(around) == "variable_declaration";
        return !nearer_ || ts_node_eq(declares ? parse::parent_of(around) : around, root_);
    }

    TSNode root_;
    std::string_view name_;
    std::string_view source_;
    bool nearer_; // another variable of the file has the name
};

} // namespace

bool returns_one(TSNode root, std::string_view source) {
    TSNode last{};
    std::vector<TSNode> early;
    for (std::vector<TSNode> blocks{root}; !blocks.empty();) {
        const TSNode block = blocks.back();
        blocks.pop_back();
        for (const TSNode each : parse::named_children(block)) {
            const auto type = parse::type_of(each);
            if (type == "return_statement") {
                const bool ends = ts_node_eq(block, root);
                last = ends ? given_back(each) : last;
                if (!ends && may_have_members(given_back(each))) {
                    early.push_back(given_back(each));
                }
            } else if (type == "block" || type.ends_with("_statement")) {
                blocks.push_back(each); // `if x then`, `else`, `do`: a function is none of them
            }
        }
    }
    const auto table = [&](TSNode value) {
        value = table_in(value, source);
        return ts_node_is_null(value) ? std::string_view{} : parse::node_text(value, source);
    };
    return early.empty() ||
           (!ts_node_is_null(last) &&
            std::ranges::all_of(early, [&](TSNode value) { return table(value) == table(last); }));
}

bool returns_declared(TSNode root, std::string_view name, std::string_view source) {
    return variable(root, name, source).values <= 1;
}

void mark_handed(FileFacts& f, TSNode root, std::string_view source) {
    if (!returns_one(root, source)) {
        return;
    }
    const auto& returned = f.namespace_aliases->target;
    const Handed handed(root, returned.size() == 1 ? f.str(returned.front()) : std::string_view{},
                        source);
    std::vector<std::uint32_t> given;      // names, each of which `strings` holds once
    const bool sets = f.language == "lua"; // Luau has no such words
    auto environment = sets ? handed.environment() : Span{kNone, kNone};
    const auto& refs = f.refs;
    for (std::size_t r = 0; r < refs.size(); ++r) {
        if (refs.receiver[r].length != 0) {
            continue;
        }
        const auto at = refs.range[r].bytes;
        if (refs.context[r] == RefContext::call) {
            if (sets && f.str(refs.name[r]) == "module" && handed.is_module()) {
                environment.begin = std::min(environment.begin, at.begin);
            }
        } else if (refs.context[r] == RefContext::read && keeps_its_name(source, at) &&
                   handed.has(at)) {
            given.push_back(refs.name[r].offset);
        }
    }
    std::ranges::sort(given);
    auto& defs = f.defs;
    for (std::size_t d = 0; d < defs.size(); ++d) {
        const bool bare = defs.parent[d] == kNone &&
                          defs.qualified_name[d].length == defs.name[d].length &&
                          (callable(defs.kind[d]) || holds_value(defs.kind[d]));
        const auto stands = defs.range[d].bytes.begin;
        const bool global = defs.visibility[d] == Visibility::unspecified &&
                            stands >= environment.begin && stands < environment.end;
        if (bare && (global || std::ranges::binary_search(given, defs.name[d].offset))) {
            defs.modifiers[d] |= modifier::handed;
        }
    }
}

} // namespace ulsp::analysis::extract::detail
