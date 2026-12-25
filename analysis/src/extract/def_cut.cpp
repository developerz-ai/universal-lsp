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

/// The neighbours of [begin, end) among the children of `list`, comments left out; `note`: the
/// comment that follows it.
struct Neighbours {
    TSNode before{};
    TSNode after{};
    TSNode note{};
};

Neighbours neighbours(TSNode list, Span at) {
    Neighbours out;
    for (const TSNode child : parse::children(list)) {
        const auto begin = ts_node_start_byte(child);
        const auto end = ts_node_end_byte(child);
        if (begin == end) {
            continue; // `;` that a line's end stands for
        }
        if (end <= at.begin) {
            out.before = is_comment(child) ? out.before : child;
        } else if (begin >= at.end) {
            if (!is_comment(child)) {
                out.after = child;
                break;
            }
            out.note = ts_node_is_null(out.note) ? child : out.note;
        }
    }
    return out;
}

class Cutter {
public:
    explicit Cutter(const CutSource& from) : source_(from.source), from_(from) {}

    Cut own_part(std::uint32_t row, TSNode outer, Span whole) const {
        if (shares_its_node(row)) {
            return name_alone(row);
        }
        const TSNode list = parse::parent_of(outer);
        if (ts_node_is_null(list)) {
            return {{lines(whole, {})}, {}};
        }
        if (by_position(list)) {
            return uncertain("it is one of several values that go by their position");
        }
        const auto beside = neighbours(list, whole);
        if (!is_token(beside.after, ",") && !opens(beside.before)) { // `return function f() {};`
            return uncertain("it is a part of the `" + text_of(list) + "` around it");
        }
        if (gives_the_next_its_value(outer)) {
            return uncertain("the constant after it takes its value from it");
        }
        return {without(whole, list), {}};
    }

    std::uint32_t next(TSNode outer, Span whole) const {
        const TSNode list = parse::parent_of(outer);
        if (!ts_node_is_null(list)) {
            if (const auto beside = neighbours(list, whole); is_separator(beside.after)) {
                whole.end = ts_node_end_byte(beside.after);
            }
            whole.end = with_note(whole, neighbours(list, whole).note);
        }
        return rest_of_line(whole.end).empty() ? line_after(whole.end) : whole.end;
    }

private:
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
        const auto inside = [&](std::uint32_t other) {
            while (other != kNone && other != row) {
                other = defs.parent[other];
            }
            return other == row;
        };
        for (std::uint32_t other = 0; other < defs.size(); ++other) {
            if (other != row && defs.range[other].bytes == mine &&
                ts_node_eq(from_.nodes[other], from_.nodes[row]) &&
                defs.kind[other] != DefKind::route && !inside(other)) {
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
        const auto beside = neighbours(list, at);
        const std::string_view type = ts_node_type(list);
        if (type == "array_pattern") { // `const [a, b]`: `[, b]` keeps its place
            return {is_token(beside.after, ",") ? std::vector{at} : without(at, list), {}};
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
        const bool ends = is_separator(beside.after) || ts_node_is_null(beside.after) ||
                          ts_node_eq(beside.after, of_all);
        if (by_position(list) || valued || has_token(list, "=") || !ends) {
            return uncertain(several);
        }
        return {without(at, list), {}};
    }

    static bool has_token(TSNode node, std::string_view token) {
        return std::ranges::any_of(parse::children(node),
                                   [&](TSNode child) { return is_token(child, token); });
    }

    static bool has_commas(TSNode node) { return has_token(node, ","); }

    /// Whether a list may begin, or go on, after `before`: nothing, another of its elements, a
    /// bracket or the word that opens a block. `return`, `=` and `=>` want what follows them.
    static bool opens(TSNode before) {
        constexpr std::array<std::string_view, 11> openers{
            "{", "(", "[", ":", "do", "begin", "then", "is", "where", "of", "struct"};
        return ts_node_is_null(before) || ts_node_is_named(before) || is_separator(before) ||
               std::ranges::find(openers, std::string_view(ts_node_type(before))) != openers.end();
    }

    /// Go's `const ( A = iota; B )`: B has the expression of A.
    static bool gives_the_next_its_value(TSNode node) {
        constexpr std::string_view value = "value";
        const auto valued = [&](TSNode spec) {
            return !ts_node_is_null(ts_node_child_by_field_name(
                spec, value.data(), static_cast<std::uint32_t>(value.size())));
        };
        if (std::string_view(ts_node_type(node)) != "const_spec" || !valued(node)) {
            return false;
        }
        for (const TSNode next : parse::siblings_after(node)) {
            if (std::string_view(ts_node_type(next)) == "const_spec") {
                return !valued(next);
            }
        }
        return false;
    }

    /// `at` with the separator that goes with it: the one after it, or, of the last, the one
    /// before. Every variant of `| A | B` has its `|` before it.
    std::vector<Span> without(Span at, TSNode list) const {
        const auto beside = neighbours(list, at);
        // The `;` after the last of `int a, b;` ends them all.
        const bool last = is_token(beside.before, ",") && !is_token(beside.after, ",");
        if (is_separator(beside.after) && !last && !is_token(beside.before, "|")) {
            at.end = ts_node_end_byte(beside.after);
            return {lines(at, neighbours(list, at).note)};
        }
        if (!is_separator(beside.before)) {
            return {lines(at, beside.note)};
        }
        const Span mark{ts_node_start_byte(beside.before), ts_node_end_byte(beside.before)};
        if (blank(source_.substr(mark.end, at.begin - mark.end))) {
            return {lines({mark.begin, at.end}, beside.note)};
        }
        if (is_token(beside.before, ";")) { // which ends the one before it
            return {lines(at, beside.note)};
        }
        return {mark, lines(at, beside.note)};
    }

    /// `at`, with its lines when they hold nothing else but a comment on it, else with the
    /// space it leaves beside what does.
    Span lines(Span at, TSNode note) const {
        const auto start = static_cast<std::uint32_t>(source_.substr(0, at.begin).rfind('\n') + 1);
        const bool first = blank(source_.substr(start, at.begin - start)); // npos + 1 is 0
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

std::uint32_t next_after(const CutSource& from, TSNode outer, Span whole) {
    return Cutter(from).next(outer, whole);
}

} // namespace ulsp::analysis::extract::detail
