// The tests of a file, and the definitions that they are by their titles
// (docs/plugins/authoring.md: `@test`, `@test.title`, `@test.fixture`).
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/time_limit.hpp"
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "def_attributes.hpp"
#include "engine/core/one_line.hpp"
#include "interner.hpp"

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

/// The class whose body `node` stands in, or the file: what Python's `pytestmark` is said of.
TSNode body_around(TSNode node) {
    for (auto up = parse::parent_of(node); !ts_node_is_null(up); up = parse::parent_of(up)) {
        node = up;
        if (!ts_node_is_null(parse::field(up, "body"))) {
            break;
        }
    }
    return node;
}

/// The first text of `("reads a frame", "[net]")`; what is no list of them is itself.
std::string_view first_string(std::string_view list) {
    const auto open = list.starts_with('(') ? list.find('"') : std::string_view::npos;
    if (open == std::string_view::npos) {
        return list;
    }
    auto end = open + 1;
    while (end < list.size() && list[end] != '"') {
        end += list[end] == '\\' ? 2U : 1U;
    }
    return list.substr(open, end + 1 - open);
}

/// `it` of `it.skip("opens", ...)`.
std::string_view first_word(std::string_view text) {
    const auto end = std::ranges::find_if_not(text, [](char c) {
        return c == '_' || c == '$' || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
               (c >= 'a' && c <= 'z');
    });
    return text.substr(0, static_cast<std::size_t>(end - text.begin()));
}

} // namespace

std::string Collector::title(TSNode first, TSNode last, std::string_view source) {
    std::string out;
    if (!ts_node_is_null(first) && !ts_node_eq(first, last)) {
        out = unquote(parse::node_text(first, source));
        out += '.';
    }
    out += unquote(first_string(parse::node_text(last, source)));
    return core::one_line(std::move(out));
}

void Collector::title_tests() {
    if (tests_.empty()) {
        return;
    }
    std::pmr::unordered_set<std::uint64_t> replaced(scratch_);
    std::pmr::unordered_set<std::uint64_t> defined(scratch_);
    for (const auto& t : tests_) {
        if (t.titled) {
            replaced.insert(span_key(t.node));
        }
    }
    std::erase_if(defs_, [&](const RawDef& d) {
        return d.route == nullptr && replaced.contains(span_key(d.node));
    });
    for (const auto& d : defs_) {
        if (d.route == nullptr) {
            defined.insert(span_key(d.node));
            defined.insert(span_key(d.name));
        }
    }
    std::pmr::unordered_set<std::string_view> own(scratch_);
    for (const auto& d : defs_) {
        if (!no_defs_.contains(d.node.id)) { // `const test = require("node:test")` is an import
            own.insert(parse::node_text(d.name, source_));
        }
    }
    for (const auto& t : tests_) {
        const bool named = !ts_node_is_null(t.name) && !zero_width(t.name);
        // `test("dev", regex)`, where the file has a function `test`, is a call like any other.
        const bool called =
            !t.titled && own.contains(first_word(parse::node_text(t.node, source_)));
        if (t.kind == TestKind::suite || !named || called || defined.contains(span_key(t.name)) ||
            title(t.title, t.name, source_).empty() || !defined.insert(span_key(t.node)).second) {
            continue;
        }
        RawDef def{};
        def.kind = DefKind::function; // or a method, in a class of tests: add_defs()
        def.node = t.node;
        def.name = t.name;
        def.rules = t.rules;
        def.from_rules = true;
        def.titled = true;
        def.title = t.title;
        def.receiver = t.fixture;
        defs_.push_back(def);
    }
}

TSNode Collector::decorated_by(TSNode node) {
    for (auto up = node, below = TSNode{}; !ts_node_is_null(up);
         below = up, up = parse::parent_of(up)) {
        const auto on = parse::field(up, "definition");
        if (!ts_node_is_null(on)) {
            return ts_node_eq(on, below) ? TSNode{} : on;
        }
    }
    return {};
}

void Collector::keep_provided() {
    if (not_provided_.empty()) {
        return;
    }
    std::pmr::unordered_map<const void*, std::vector<std::string_view>> others(scratch_);
    for (const auto names : not_provided_) {
        const auto decorated = decorated_by(names);
        const auto on = ts_node_is_null(decorated) ? body_around(names) : decorated;
        auto text = unquote(parse::node_text(names, source_));
        while (!text.empty()) {
            const auto end = text.find(',');
            auto name = text.substr(0, end);
            name.remove_prefix(std::min(name.find_first_not_of(" \t"), name.size()));
            others[on.id].push_back(name.substr(0, name.find_last_not_of(" \t") + 1));
            text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        }
    }
    std::erase_if(refs_, [&](const RawRef& r) {
        parse::TimeLimit::check();
        const auto name = parse::node_text(r.name, source_);
        // Handed to a class or a file, it is to each test in that.
        for (auto up = r.name; r.provided && !ts_node_is_null(up); up = parse::parent_of(up)) {
            const auto on = others.find(up.id);
            if (on != others.end() && std::ranges::find(on->second, name) != on->second.end()) {
                return true;
            }
        }
        return false;
    });
}

void Collector::add_tests(FileFacts& f, Interner& intern, const Rows& rows) {
    const auto marker = [](const RawTest& t) {
        return std::tuple{span_key(t.node), ts_node_is_null(t.name) ? 0 : span_key(t.name), t.kind};
    };
    std::ranges::sort(tests_, {}, marker);
    // A test matches once per attribute that marks it (`[TestCase(1)] [TestCase(2)]`).
    const auto repeated = std::ranges::unique(tests_, {}, marker);
    tests_.erase(repeated.begin(), repeated.end());
    // What a narrower pattern says is a test by its name alone, a wider one has called a test.
    std::vector<std::uint64_t> named; // sorted, as they are
    for (const auto& t : tests_) {
        if (t.kind == TestKind::named) {
            named.push_back(span_key(t.node));
        }
    }
    std::erase_if(tests_, [&](const RawTest& t) {
        return t.kind == TestKind::test && std::ranges::binary_search(named, span_key(t.node));
    });
    for (const auto& t : tests_) {
        auto def = kNone;
        auto kind = t.kind;
        if (const auto it = rows.by_node_span.find(span_key(t.node));
            it != rows.by_node_span.end()) {
            def = rows.emitted[it->second];
            kind = def != kNone && rows.kept[it->second]->titled ? TestKind::titled : kind;
        } else if (!ts_node_is_null(t.name)) {
            if (const auto n = rows.by_name_span.find(span_key(t.name));
                n != rows.by_name_span.end()) {
                def = rows.emitted[n->second];
            }
        }
        f.tests.kind.push_back(kind);
        f.tests.name.push_back(ts_node_is_null(t.name) ? StrRef{}
                                                       : intern(title(t.title, t.name, source_)));
        f.tests.range.push_back(range_of(t.node));
        f.tests.def.push_back(def);
    }
    // What tests are handed, after them. Several patterns may say a part each of one.
    const auto place = [](const RawProvider& p) {
        const bool own = ts_node_is_null(p.name);
        return std::tuple{span_key(p.node), own, own ? 0 : span_key(p.name)};
    };
    std::ranges::sort(providers_, {}, place);
    for (auto p = providers_.begin(); p != providers_.end();) {
        const auto next = std::find_if(p, providers_.end(), [&](const RawProvider& other) {
            return span_key(other.node) != span_key(p->node);
        });
        const auto row = rows.by_node_span.find(span_key(p->node));
        // One whose name is too long to give is no definition: nothing can ask for it.
        const auto def = row == rows.by_node_span.end() ? kNone : rows.own[row->second];
        const bool all = std::any_of(p, next, [](const RawProvider& o) { return o.everywhere; });
        for (auto each = p; def != kNone && each != next; ++each) {
            const bool own = ts_node_is_null(each->name);
            if (each != p && (own || ts_node_eq(each->name, std::prev(each)->name))) {
                continue; // its own name where it is given others, and what two patterns say
            }
            auto name = unquote(parse::node_text(each->name, source_));
            name.remove_prefix(name.starts_with(':') ? 1 : 0); // Ruby's `aliases: [:box]`
            f.tests.kind.push_back(all ? TestKind::everywhere : TestKind::provider);
            f.tests.name.push_back(own ? f.defs.name[def] : intern(name));
            f.tests.range.push_back(range_of(p->node));
            f.tests.def.push_back(def);
        }
        p = next;
    }
}

} // namespace ulsp::analysis::extract::detail
