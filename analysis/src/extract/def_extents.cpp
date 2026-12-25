#include "def_extents.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "def_cut.hpp"

#include <algorithm>
#include <array>
#include <functional>

namespace ulsp::analysis::extract::detail {
namespace {

constexpr int kDeepest = 6; // `export default` in a declaration in a statement

template <std::size_t N>
bool has_any(std::string_view type, const std::array<std::string_view, N>& parts) {
    return std::ranges::any_of(
        parts, [&](std::string_view part) { return type.find(part) != std::string_view::npos; });
}

bool same_span(TSNode a, TSNode b) {
    return ts_node_start_byte(a) == ts_node_start_byte(b) &&
           ts_node_end_byte(a) == ts_node_end_byte(b);
}

class Reader {
public:
    explicit Reader(const ExtentSource& from) : from_(from), defs_(from.defs) {}

    std::vector<DefHead> heads(std::uint32_t row) const {
        Above above;
        TSNode node = from_.nodes[row];
        for (int depth = 0; depth < kDeepest; ++depth) {
            heads_before(node, above);
            const TSNode around = parse::parent_of(node);
            if (is_top(around) ||
                (!same_span(around, node) && !declares(around) && !one_declarator(around, node))) {
                break;
            }
            node = around;
        }
        const Span doc = doc_of(row, above);
        if (!doc.empty() && std::ranges::none_of(above.heads, [&](const DefHead& h) {
                return h.at.begin <= doc.begin && doc.end <= h.at.end; // `@doc "..."`
            })) {
            above.heads.push_back({doc, "comment"});
        }
        std::ranges::sort(above.heads, {}, [](const DefHead& h) { return h.at.begin; });
        return std::move(above.heads);
    }

    DefExtent extent(std::uint32_t row) const {
        DefExtent out;
        TSNode node = from_.nodes[row];
        out.own = {defs_.range[row].bytes.begin,
                   std::max(defs_.range[row].bytes.end, body_end(node))};
        const bool section = defs_.range[row].bytes.end > ts_node_end_byte(node); // of a header
        Above above;
        heads_before(node, above);
        for (int depth = 0; depth < kDeepest && !section; ++depth) {
            const TSNode around = parse::parent_of(node);
            if (is_top(around) || (!same_span(around, node) && !wraps(around, node))) {
                break;
            }
            for (const TSNode part : parse::children(around)) {
                if (ts_node_start_byte(part) >= ts_node_start_byte(node)) {
                    break;
                }
                out.parts.push_back(ts_node_start_byte(part));
            }
            node = around;
            heads_before(node, above);
        }
        out.whole = {std::min(out.own.begin, ts_node_start_byte(node)),
                     std::max(out.own.end, ts_node_end_byte(node))};
        // What only the first of a function's clauses has (`@doc`, `@spec`) stays for the next.
        std::uint32_t cut_from = out.whole.begin;
        const bool goes_on = has_next_clause(row);
        for (const DefHead& head : above.heads) {
            out.parts.push_back(head.at.begin);
            out.whole.begin = std::min(out.whole.begin, head.at.begin);
        }
        if (const Span doc = doc_of(row, above); !doc.empty() && doc.begin < out.whole.begin) {
            out.parts.push_back(doc.begin);
            out.whole.begin = doc.begin;
        }
        cut_from = goes_on ? cut_from : out.whole.begin;
        std::erase_if(out.parts, [&](std::uint32_t at) { return at >= out.own.begin; });
        std::ranges::sort(out.parts, std::greater{});
        const auto twice = std::ranges::unique(out.parts);
        out.parts.erase(twice.begin(), twice.end());
        const CutSource source{defs_, from_.nodes, from_.source};
        Cut cut = section ? Cut{{{cut_from, out.whole.end}}, {}}
                          : cut_of(source, row, node, {cut_from, out.whole.end});
        out.cut = std::move(cut.spans);
        out.uncertain = std::move(cut.uncertain);
        const Beside at = beside(source, row, node, out.whole);
        out.previous = at.previous;
        out.next = at.next;
        return out;
    }

private:
    static bool is_top(TSNode around) {
        return ts_node_is_null(around) || ts_node_is_null(parse::parent_of(around));
    }

    struct Above {
        std::vector<DefHead> heads;
        TSNode top{}; // the first of them
    };

    /// The doc before `row`. One above attributes with a blank line among them is its doc to a
    /// compiler, and no FileFacts::doc.
    Span doc_of(std::uint32_t row, const Above& above) const {
        const Span doc = defs_.doc[row];
        if (!doc.empty()) {
            return doc.end <= ts_node_start_byte(from_.nodes[row]) ? doc : Span{};
        }
        return ts_node_is_null(above.top) ? Span{}
                                          : doc_above(above.top, from_.source, from_.context);
    }

    /// Dart's `int a() => 1;` is a signature, and beside it a body.
    static std::uint32_t body_end(TSNode node) {
        if (std::string_view(ts_node_type(node)).ends_with("_signature")) {
            const auto after = parse::siblings_after(node);
            if (!after.empty() &&
                std::string_view(ts_node_type(after.front())) == "function_body") {
                return ts_node_end_byte(after.front());
            }
        }
        return ts_node_end_byte(node);
    }

    /// Whether `node` says something of the definition after it, however far that is.
    bool is_head(TSNode node) const {
        if (from_.context.attribute(node)) {
            return true;
        }
        // Of the file and not of what follows: Rust's `#![..]`, C#'s `[assembly: ..]`, Kotlin's
        // `@file:..`, OCaml's `[@@@..]`. Terraform calls each `name = value` an `attribute`.
        constexpr std::array<std::string_view, 4> elsewhere{"inner_", "global_", "file_",
                                                            "floating_"};
        const std::string_view type = ts_node_type(node);
        return is_attribute(node) && type != "attribute" && !has_any(type, elsewhere) &&
               !from_.context.other(node);
    }

    /// The heads among the siblings before `node`: a comment between two of them parts nothing.
    void heads_before(TSNode node, Above& out) const {
        const TSNode around = parse::parent_of(node);
        const bool of_template =
            !ts_node_is_null(around) &&
            std::string_view(ts_node_type(around)).find("template") != std::string_view::npos &&
            declares(around);
        const auto before = parse::siblings_before(node);
        for (auto at = before.size(); at != 0; --at) {
            const TSNode sibling = before[at - 1];
            if (is_comment(sibling)) {
                continue;
            }
            if (!of_template && !is_head(sibling)) {
                break;
            }
            out.heads.push_back(
                {{ts_node_start_byte(sibling), ts_node_end_byte(sibling)}, ts_node_type(sibling)});
            out.top = sibling;
        }
    }

    /// Whether `around` is a declaration by its name, and no definition itself: `export`,
    /// `const a = 1, b = 2;`, `template <class T>`. A list of them is none.
    bool declares(TSNode around) const {
        constexpr std::array<std::string_view, 6> words{"declaration", "definition", "export",
                                                        "template",    "linkage",    "_decl"};
        const std::string_view type = ts_node_type(around);
        if (std::ranges::find(from_.wrappers, type) != from_.wrappers.end()) {
            return !from_.context.other(around);
        }
        return has_any(type, words) && !type.ends_with("_list") && !type.ends_with("_body") &&
               !type.ends_with("declarations") && !from_.context.other(around);
    }

    bool defines(TSNode node) const {
        const auto first = std::ranges::lower_bound(defs_.range, ts_node_start_byte(node), {},
                                                    [](const Range& r) { return r.bytes.begin; });
        return first != defs_.range.end() && first->bytes.begin < ts_node_end_byte(node);
    }

    /// `virtual double area() const = 0;`, `void (*pick(int))(int);`: C and C++ write a name's
    /// type around it, on both sides. Not where `around` declares another beside it.
    bool one_declarator(TSNode around, TSNode node) const {
        const auto is_declarator = [](TSNode n) {
            return std::string_view(ts_node_type(n)).find("declarator") != std::string_view::npos;
        };
        if (!is_declarator(node) || (!is_declarator(around) && !declares(around))) {
            return false;
        }
        return std::ranges::none_of(parse::children(around), [&](TSNode child) {
            return std::string_view(ts_node_type(child)) == "," ||
                   (ts_node_is_named(child) && !ts_node_eq(child, node) && defines(child));
        });
    }

    /// Whether `around` is there for `node` alone, with no more after it than its end.
    bool wraps(TSNode around, TSNode node) const {
        if (one_declarator(around, node)) {
            return true;
        }
        const auto end = ts_node_end_byte(node);
        const auto tail = from_.source.substr(end, ts_node_end_byte(around) - end);
        if (tail.find_first_not_of(" \t\r\n;,.") != std::string_view::npos) {
            return false;
        }
        if (ts_node_start_byte(around) == ts_node_start_byte(node)) {
            return true;
        }
        if (!declares(around)) {
            return false;
        }
        for (const TSNode before : parse::children(around)) {
            if (ts_node_start_byte(before) >= ts_node_start_byte(node)) {
                break;
            }
            const std::string_view type = ts_node_type(before);
            if (type == "=" || type == "," || type == ts_node_type(node) ||
                (ts_node_is_named(before) && !is_attribute(before) && defines(before))) {
                return false;
            }
        }
        return true;
    }

    /// Whether the next definition beside `row` is of the same name: a clause of one Elixir
    /// function. Only there does a statement (`@doc.attribute`) say something of all of them.
    bool has_next_clause(std::uint32_t row) const {
        for (auto next = row + 1; next < defs_.size(); ++next) {
            if (defs_.parent[next] == defs_.parent[row]) {
                const auto a = defs_.qualified_name[row];
                const auto b = defs_.qualified_name[next];
                return a.offset == b.offset && a.length == b.length &&
                       defs_.kind[next] == defs_.kind[row] && clause_heads(row);
            }
        }
        return false;
    }

    bool clause_heads(std::uint32_t row) const {
        const auto before = parse::siblings_before(from_.nodes[row]);
        return !before.empty() && from_.context.attribute(before.back()).has_value();
    }

    const ExtentSource& from_;
    const Defs& defs_;
};

} // namespace

void def_extents(const ExtentSource& from, DefExtents& out) {
    const Reader reader(from);
    out.heads.clear();
    out.heads.reserve(from.defs.size());
    for (std::uint32_t row = 0; row < from.defs.size(); ++row) {
        out.heads.push_back(reader.heads(row));
    }
    if (out.row < from.defs.size()) {
        out.target = reader.extent(out.row);
    }
}

} // namespace ulsp::analysis::extract::detail
