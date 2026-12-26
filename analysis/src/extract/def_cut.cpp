#include "def_cut.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "doc_comments.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::extract::detail {
namespace {

Cut uncertain(std::string why) {
    return {{}, std::move(why)};
}

bool contains(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

bool is_token(TSNode node, std::string_view text) {
    return !ts_node_is_null(node) && !ts_node_is_named(node) && ts_node_type(node) == text;
}

/// `,`, `;` or `|`: what stands between two of a list and says nothing itself.
bool is_separator(TSNode node) {
    return is_token(node, ",") || is_token(node, ";") || is_token(node, "|");
}

/// A list whose values mean something by where they stand: one less moves the others.
bool by_position(TSNode list) {
    const std::string_view type = ts_node_type(list);
    return (contains(type, "argument") && !contains(type, "definition")) ||
           contains(type, "array") || contains(type, "tuple") || contains(type, "pattern_list");
}

struct Child {
    TSNode node{};
    std::string_view field; // of its parent; empty: none
};

/// What stands in a list at [begin, end), and the neighbours of it, comments left out; `note`:
/// the comment that follows it.
struct Neighbours {
    Child self;
    Child before;
    Child after;
    TSNode note{};
};

Neighbours neighbours(TSNode list, Span at, std::string_view source) {
    Neighbours out;
    auto children = parse::children(list);
    for (auto it = children.begin(); it != children.end(); ++it) {
        const TSNode node = *it;
        const auto begin = ts_node_start_byte(node);
        const auto end = ts_node_end_byte(node);
        if (source.substr(begin, end - begin).find_first_not_of(" \t\r\n") ==
            std::string_view::npos) {
            continue; // the end of a line, or the `;` it stands for
        }
        const char* field = it.field();
        const Child child{node, field == nullptr ? std::string_view() : field};
        if (end <= at.begin) {
            out.before = is_comment(node) ? out.before : child;
        } else if (begin < at.end) {
            out.self = child; // the last of them: heads stand before it
        } else if (!is_comment(node)) {
            out.after = child;
            break;
        } else {
            out.note = ts_node_is_null(out.note) ? node : out.note;
        }
    }
    return out;
}

/// Whether `self` is one of several alike and not a part of one thing: a statement of a block,
/// a member of a class, an element between commas; not the `struct a {}` of `struct a {} b;`,
/// what `return` returns, or the body of an `if`.
bool is_element(const Neighbours& at) {
    if (is_token(at.after.node, ",")) {
        return true;
    }
    if (!ts_node_is_null(at.self.node) &&
        std::string_view(ts_node_type(at.self.node)).ends_with("start_tag")) {
        return false; // `<p id="total">`, without its `</p>`
    }
    const auto other_part = [&](const Child& beside) {
        return !ts_node_is_null(beside.node) && ts_node_is_named(beside.node) &&
               !at.self.field.empty() && !beside.field.empty() && beside.field != at.self.field;
    };
    if (other_part(at.before) || other_part(at.after)) {
        return false;
    }
    if (ts_node_is_null(at.before.node) || ts_node_is_named(at.before.node) ||
        is_separator(at.before.node)) {
        return true;
    }
    constexpr std::array<std::string_view, 11> openers{
        "{", "(", "[", "do", "begin", "then", "is", "where", "of", "struct", "sig"};
    constexpr std::array<std::string_view, 3> ends{")", "]", ":"}; // `[table]`, `public:`
    const std::string_view type = ts_node_type(at.before.node);
    return std::ranges::find(openers, type) != openers.end() ||
           (type.starts_with('#') && type.size() > 1) || // `#else`
           (at.self.field.empty() && std::ranges::find(ends, type) != ends.end());
}

class Cutter {
public:
    explicit Cutter(const CutSource& from) : source_(from.source), from_(from) {}

    Cut own_part(std::uint32_t row, TSNode outer, Span whole) const {
        if (shares_its_node(row)) {
            return name_alone(row);
        }
        outer = level(row, outer, whole);
        if (holds_another(row, whole)) {
            return uncertain("the statement it is in has another definition");
        }
        const TSNode list = parse::parent_of(outer);
        if (ts_node_is_null(list)) {
            return {{lines(whole, {})}, {}};
        }
        if (by_position(list)) {
            return uncertain("it is one of several values that go by their position");
        }
        if (!is_element(neighbours(list, whole, source_))) {
            return uncertain("it is a part of the `" + text_of(list) + "` around it");
        }
        if (says_the_next_ones(outer)) {
            return uncertain("a constant after it has another value without it");
        }
        if (is_whole_block(list, whole)) {
            return uncertain("it is all there is in the block around it");
        }
        return {without(whole, list), {}};
    }

    Beside beside(std::uint32_t row, TSNode outer, Span whole) const {
        outer = level(row, outer, whole);
        const TSNode list = parse::parent_of(outer);
        const auto start = line_of(whole.begin);
        // In the middle of a line a text may stand between two statements, not in one.
        bool splits = true;
        auto end = whole.end;
        if (!ts_node_is_null(list)) {
            const auto at = neighbours(list, whole, source_);
            splits = !by_position(list) && is_element(at);
            if (is_separator(at.after.node)) {
                end = ts_node_end_byte(at.after.node);
            }
            end = with_note({whole.begin, end}, neighbours(list, {whole.begin, end}, source_).note);
        }
        const bool first = blank(source_.substr(start, whole.begin - start));
        return {first || !splits ? start : whole.begin,
                rest_of_line(end).empty() || !splits ? line_after(end) : end};
    }

private:
    /// The node of definition `row` that stands in a list: of several of one extent (the one
    /// class of a Ruby module, and the module's body) the outermost that does. A route is the
    /// string in a call, `app.get("/users", show)`: the call goes with it, and `whole` grows to
    /// that.
    TSNode level(std::uint32_t row, TSNode outer, Span& whole) const {
        if (from_.defs.kind[row] == DefKind::route) {
            for (TSNode around = parse::parent_of(outer);
                 !ts_node_is_null(around) && is_call_part(around);
                 around = parse::parent_of(around)) {
                outer = around;
                whole = {std::min(whole.begin, ts_node_start_byte(outer)),
                         std::max(whole.end, ts_node_end_byte(outer))};
            }
            return outer;
        }
        TSNode in_list = outer;
        for (TSNode node = from_.nodes[row];; node = parse::parent_of(node)) {
            const TSNode list = parse::parent_of(node);
            if (ts_node_start_byte(node) == ts_node_start_byte(outer) &&
                ts_node_end_byte(node) == ts_node_end_byte(outer) &&
                (ts_node_is_null(list) ||
                 (!by_position(list) && is_element(neighbours(list, whole, source_))))) {
                in_list = node;
            }
            if (ts_node_eq(node, outer)) {
                return in_list;
            }
        }
    }

    static bool is_call_part(TSNode node) {
        const std::string_view type = ts_node_type(node);
        return contains(type, "call") || contains(type, "argument") || contains(type, "suffix") ||
               contains(type, "invocation") || contains(type, "member") ||
               type == "expression_statement";
    }

    /// Whether a definition besides `row`, and not in it, starts in `whole`.
    bool holds_another(std::uint32_t row, Span whole) const {
        const auto& defs = from_.defs;
        for (std::uint32_t other = 0; other < defs.size(); ++other) {
            const Span at = defs.range[other].bytes;
            if (other != row && defs.kind[row] == DefKind::route && at.begin >= whole.begin &&
                at.begin < whole.end && !is_inside(other, row)) {
                return true;
            }
        }
        return false;
    }

    /// Whether `other` is `row` or in it.
    bool is_inside(std::uint32_t other, std::uint32_t row) const {
        while (other != kNone && other != row) {
            other = from_.defs.parent[other];
        }
        return other == row;
    }

    /// Whether `whole` is all that a block by indentation holds: Python's grammar takes a
    /// `class A:` with nothing below it for a whole one, and Python does not. In YAML a list's
    /// item would turn into null.
    bool is_whole_block(TSNode list, Span whole) const {
        const std::string_view type = ts_node_type(list);
        const bool yaml = type == "block_mapping" || type == "block_node";
        if (type != "block" && type != "class_body" && !yaml) {
            return false;
        }
        for (const TSNode child : parse::children(list)) {
            const bool apart =
                ts_node_end_byte(child) <= whole.begin || ts_node_start_byte(child) >= whole.end;
            if (apart && !is_comment(child)) {
                return false; // a bracket too
            }
        }
        const TSNode around = parse::parent_of(list);
        const auto before =
            neighbours(around, {ts_node_start_byte(list), ts_node_end_byte(list)}, source_)
                .before.node;
        return yaml || is_token(before, ":");
    }

    std::string text_of(TSNode node) const {
        constexpr std::size_t longest = 60;
        const auto begin = ts_node_start_byte(node);
        const auto text = source_.substr(begin, ts_node_end_byte(node) - begin);
        const auto line = text.substr(0, std::min(text.find_first_of("\r\n"), text.size()));
        return line.size() == text.size() && line.size() <= longest
                   ? std::string(line)
                   : std::string(ts_node_type(node));
    }

    /// `int a, b;`, `const { a, b } = f()`: one node, several names. A route is what its
    /// handler serves, and goes with it.
    bool shares_its_node(std::uint32_t row) const {
        const auto& defs = from_.defs;
        const auto mine = defs.range[row].bytes;
        for (std::uint32_t other = 0; other < defs.size(); ++other) {
            if (other != row && defs.range[other].bytes == mine &&
                ts_node_eq(from_.nodes[other], from_.nodes[row]) &&
                defs.kind[other] != DefKind::route && !is_inside(other, row)) {
                return true;
            }
        }
        return false;
    }

    /// The name's own part of the declaration it shares with others.
    Cut name_alone(std::uint32_t row) const {
        const TSNode all = from_.nodes[row];
        const Span name = from_.defs.name_range[row].bytes;
        TSNode part = ts_node_named_descendant_for_byte_range(all, name.begin, name.end);
        TSNode list = parse::parent_of(part);
        while (!ts_node_eq(part, all) && !has_commas(list)) {
            part = list;
            list = parse::parent_of(part);
        }
        const std::string several = "`" + text_of(all) + "` declares several names in one";
        if (ts_node_eq(part, all)) {
            return uncertain(several);
        }
        const Span at{ts_node_start_byte(part), ts_node_end_byte(part)};
        const auto beside = neighbours(list, at, source_);
        const std::string_view type = ts_node_type(list);
        if (type == "array_pattern") { // `const [a, b]`: `[, b]` keeps its place
            return {is_token(beside.after.node, ",") ? std::vector{at} : without(at, list), {}};
        }
        if (type == "object_pattern") { // by name, but for what `...rest` then gets too
            for (const TSNode child : parse::named_children(list)) {
                if (contains(ts_node_type(child), "rest")) {
                    return uncertain("`...` in the same pattern would take its value in");
                }
            }
            return {without(at, list), {}};
        }
        const auto end = ts_node_end_byte(list);
        const auto rest = source_.substr(end, ts_node_end_byte(all) - end);
        const bool valued = rest.find_first_not_of(" \t\r\n;") != std::string_view::npos;
        // Go's `x, y int`: the type after the last name is that of all.
        const TSNode of_all = ts_node_child_by_field_name(list, "type", 4);
        const bool ends = is_separator(beside.after.node) || ts_node_is_null(beside.after.node) ||
                          ts_node_eq(beside.after.node, of_all);
        // Go's `C, D` below `A, B = iota, 2`: by position too.
        if (by_position(list) || is_const_spec(list) || valued || has_token(list, "=") || !ends) {
            return uncertain(several);
        }
        return {without(at, list), {}};
    }

    static bool has_token(TSNode node, std::string_view token) {
        return std::ranges::any_of(parse::children(node),
                                   [&](TSNode child) { return is_token(child, token); });
    }

    static bool has_commas(TSNode node) { return has_token(node, ","); }

    /// Go's `const ( A = iota; B; C )`: B and C have the expression of A, and `iota` counts the
    /// lines before each.
    bool says_the_next_ones(TSNode node) const {
        if (!is_const_spec(node)) {
            return false;
        }
        const auto value = [](TSNode spec) {
            constexpr std::string_view field = "value";
            return ts_node_child_by_field_name(spec, field.data(),
                                               static_cast<std::uint32_t>(field.size()));
        };
        const auto counts = [&](TSNode expression) {
            return contains(parse::node_text(expression, source_), "iota");
        };
        const bool valued = !ts_node_is_null(value(node));
        bool counted = valued && counts(value(node)); // the expression that is in force
        for (const TSNode spec : parse::siblings_before(node)) {
            if (!valued && is_const_spec(spec) && !ts_node_is_null(value(spec))) {
                counted = counts(value(spec));
            }
        }
        bool first = true;
        for (const TSNode next : parse::siblings_after(node)) {
            if (!is_const_spec(next)) {
                continue;
            }
            const auto own = value(next);
            counted = ts_node_is_null(own) ? counted : counts(own);
            if (counted || (first && valued && ts_node_is_null(own))) {
                return true;
            }
            first = false;
        }
        return false;
    }

    static bool is_const_spec(TSNode node) {
        return std::string_view(ts_node_type(node)) == "const_spec";
    }

    /// `at` with the separator that goes with it: the one after it, or, of the last, the one
    /// before. Every variant of `| A | B` has its `|` before it.
    std::vector<Span> without(Span at, TSNode list) const {
        const auto beside = neighbours(list, at, source_);
        const TSNode before = beside.before.node;
        const TSNode after = beside.after.node;
        // The `;` after the last of `int a, b;` ends them all; Zig's `a: u8, fn b() {}` has the
        // `,` of a field before a function.
        const bool last = is_token(before, ",") && !is_token(after, ",") &&
                          (ts_node_is_null(after) || !ts_node_is_named(after) ||
                           ends_like_the_one_before(at, list));
        if (is_separator(after) && !last && !is_token(before, "|")) {
            at.end = ts_node_end_byte(after);
            return {lines(at, neighbours(list, at, source_).note)};
        }
        if (!last && !is_token(before, "|")) {
            return {lines(at, beside.note)};
        }
        const Span mark{ts_node_start_byte(before), ts_node_end_byte(before)};
        if (blank(source_.substr(mark.end, at.begin - mark.end))) {
            return {lines({mark.begin, at.end}, beside.note)};
        }
        return {mark, lines(at, beside.note)};
    }

    /// Whether what stands at `at` is of the type of the element before it.
    static bool ends_like_the_one_before(Span at, TSNode list) {
        TSNode before{};
        for (const TSNode child : parse::named_children(list)) {
            if (ts_node_end_byte(child) > at.begin) {
                return !ts_node_is_null(before) && ts_node_symbol(before) == ts_node_symbol(child);
            }
            before = is_comment(child) ? before : child;
        }
        return false;
    }

    /// `at`, with its lines when they hold nothing else but a comment on it, else with the
    /// space it leaves beside what does.
    Span lines(Span at, TSNode note) const {
        const auto start = line_of(at.begin);
        const bool first = blank(source_.substr(start, at.begin - start));
        if (first) {
            at.end = with_note(at, note);
        }
        if (!rest_of_line(at.end).empty()) {
            const bool gap =
                first || is_space(at.begin - 1) || contains("([{", source_.substr(at.begin - 1, 1));
            while (gap && is_space(at.end)) {
                ++at.end;
            }
            return at;
        }
        if (first) {
            return {start, line_after(at.end)};
        }
        while (at.begin > start && is_space(at.begin - 1)) {
            --at.begin;
        }
        return at;
    }

    /// The end of `at`, or of the comment after it that ends its last line.
    std::uint32_t with_note(Span at, TSNode note) const {
        if (ts_node_is_null(note) || ts_node_start_byte(note) < at.end) {
            return at.end;
        }
        const auto end = ts_node_end_byte(note);
        return blank(source_.substr(at.end, ts_node_start_byte(note) - at.end)) &&
                       rest_of_line(end).empty()
                   ? end
                   : at.end;
    }

    bool is_space(std::uint32_t at) const {
        return at < source_.size() && (source_[at] == ' ' || source_[at] == '\t');
    }

    std::uint32_t line_of(std::uint32_t at) const { // npos + 1 is 0
        return static_cast<std::uint32_t>(source_.substr(0, at).rfind('\n') + 1);
    }

    /// The start of the line after the one that `at` ends, or the end of the text.
    std::uint32_t line_after(std::uint32_t at) const {
        if (at != 0 && source_[at - 1] == '\n') { // some nodes hold their line's end
            return at;
        }
        const auto end = source_.find('\n', at);
        return static_cast<std::uint32_t>(end == std::string_view::npos ? source_.size() : end + 1);
    }

    static bool blank(std::string_view text) {
        return text.find_first_not_of(" \t\r") == std::string_view::npos;
    }

    /// What is on the line of `at`, from there on, without the space around it.
    std::string_view rest_of_line(std::uint32_t at) const {
        if (at != 0 && source_[at - 1] == '\n') {
            return {};
        }
        const auto rest = source_.substr(at, std::min(source_.find('\n', at), source_.size()) - at);
        return blank(rest) ? std::string_view{} : rest;
    }

    std::string_view source_;
    const CutSource& from_;
};

} // namespace

Cut cut_of(const CutSource& from, std::uint32_t row, TSNode outer, Span whole) {
    return Cutter(from).own_part(row, outer, whole);
}

Beside beside(const CutSource& from, std::uint32_t row, TSNode outer, Span whole) {
    return Cutter(from).beside(row, outer, whole);
}

} // namespace ulsp::analysis::extract::detail
