// From what the queries matched to the facts of the file: the order in which its parts are made.
#include "analysis/extract/python_names.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "bindings.hpp"
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "cpp_macro_use.hpp"
#include "def_attributes.hpp"
#include "def_extents.hpp"
#include "doc_comments.hpp"
#include "import_scopes.hpp"
#include "interner.hpp"
#include "keyword_owner.hpp"
#include "scala_imports.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// What stands between the commas of `list`: `a` and `b` of `a <const>, b`. None of a list with an
/// error in it, where a comma may be missing.
static std::vector<TSNode> places(TSNode list) {
    std::vector<TSNode> out(1);
    for (const TSNode child : parse::children(list)) {
        if (ts_node_is_error(child) || ts_node_is_missing(child)) {
            return {};
        }
        if (std::string_view(ts_node_type(child)) == ",") {
            out.emplace_back();
        } else if (ts_node_is_null(out.back()) && !ts_node_is_extra(child)) {
            out.back() = child;
        }
    }
    return out;
}

/// The bodies of the Python functions and classes that stand in no other, in their order.
static std::vector<Span> outer_bodies(const FileFacts& f, std::span<const TSNode> nodes) {
    std::vector<Span> out;
    for (std::size_t d = 0; f.language == "python" && d < nodes.size(); ++d) {
        if (f.defs.parent[d] != kNone) {
            continue;
        }
        const std::string_view is = ts_node_type(nodes[d]);
        if (is != "function_definition" && is != "class_definition") {
            continue;
        }
        if (const auto body = parse::field(nodes[d], "body"); !ts_node_is_null(body)) {
            out.push_back({.begin = ts_node_start_byte(body), .end = ts_node_end_byte(body)});
        }
    }
    return out;
}

void Collector::join_import_parts() {
    for (const auto& n : part_names_) {
        if (const auto of = import_parts_.find(n.part); of != import_parts_.end()) {
            const auto& [statement, source] = of->second;
            imports_.push_back(
                {statement, TSNode{}, n.name, TSNode{}, false, false, n.name_cut, false, source});
            refs_.push_back({RefContext::import, n.name, {}, {}});
        }
    }
    part_names_.clear();
    import_parts_.clear();
    // `local a, b = require("a"), require("b")`, list by list, and each in its order.
    std::ranges::sort(listed_imports_, {}, [](const RawImportPiece& p) {
        return std::pair(ts_node_start_byte(p.name), ts_node_start_byte(p.part));
    });
    for (std::size_t i = 0; i < listed_imports_.size();) {
        const TSNode list = listed_imports_[i].name;
        const auto names = places(list);
        const auto modules = places(parse::parent_of(listed_imports_[i].part));
        for (std::size_t at = 0;
             i < listed_imports_.size() && ts_node_eq(listed_imports_[i].name, list); ++i) {
            auto p = listed_imports_[i];
            while (at < modules.size() && !ts_node_eq(modules[at], p.part)) {
                ++at;
            }
            p.name = at < std::min(modules.size(), names.size()) ? names[at] : TSNode{};
            imports_.push_back(p);
            if (!ts_node_is_null(p.name)) {
                refs_.push_back({RefContext::import, p.name, {}, {}});
            }
        }
    }
    listed_imports_.clear();
}

DocContext Collector::doc_context(const Rows& rows) const {
    return {.first_text = first_text(source_),
            .other = [&](TSNode node) { return rows.by_node_span.contains(span_key(node)); },
            .attribute = [this](TSNode node) -> std::optional<Span> {
                const auto at = doc_attributes_.find(span_key(node));
                return at == doc_attributes_.end() ? std::nullopt : std::optional(at->second);
            }};
}

void Collector::add_extents(const FileFacts& f, const Rows& rows, DefExtents& out) const {
    std::vector<std::string_view> wrappers; // of every language in the file
    std::set<const ExtractionRules*> seen;
    for (const RawDef* d : rows.kept) {
        if (d->rules != nullptr && seen.insert(d->rules).second) {
            wrappers.insert(wrappers.end(), d->rules->wrappers.begin(), d->rules->wrappers.end());
        }
    }
    const DocContext context = doc_context(rows);
    def_extents({f.defs, rows.def_nodes, source_, std::move(wrappers), context}, out);
}

void Collector::add_receiver_scopes(FileFacts& f, Interner& intern) {
    // The outer one first; `object : Port, Desk { }` has a row for each of its types.
    std::ranges::sort(receiver_scopes_, {}, [](const RawReceiverScope& s) {
        return std::tuple{ts_node_start_byte(s.block), ~ts_node_end_byte(s.block),
                          ts_node_start_byte(s.said)};
    });
    for (const auto& s : receiver_scopes_) {
        auto& out = f.namespace_directives.edit();
        out.name.push_back(intern(parse::node_text(s.said, source_)));
        out.statement.push_back(span_of(s.said));
        out.scope.push_back(span_of(s.block));
        out.scope_kind.push_back(s.called ? CppScope::block : CppScope::type);
    }
}

FileFacts Collector::finalize(std::string language, const ReceiverRules& receivers,
                              std::span<const parse::MacroSpan> macros, DefExtents* extents) && {
    FileFacts f;
    f.language = std::move(language);
    add_snippets(f);
    Interner intern(f.strings, scratch_);
    std::vector<TSNode> packages;
    if (!ts_node_is_null(package_)) {
        packages = f.language == "scala" ? scala_package(package_) : std::vector{package_};
    }
    for (const auto package : packages) {
        for (const auto part : named_leaves(package, scratch_)) {
            if (ts_node_is_extra(part) || zero_width(part)) {
                continue;
            }
            if (!f.package.empty()) {
                f.package += '.';
            }
            f.package += parse::node_text(part, source_);
        }
    }

    if (!ts_node_is_null(file_class_)) {
        elsewhere_.emplace_back(file_class_, TSNode{}); // the file itself
    }
    for (const auto& [name, here] : elsewhere_) {
        auto& given = f.namespace_aliases.edit();
        const bool of_file = ts_node_is_null(here);
        const auto at = range_of(of_file ? name : here).bytes;
        given.name.push_back(intern(parse::node_text(name, source_)));
        given.target.push_back(of_file ? StrRef{} : intern(parse::node_text(here, source_)));
        given.statement.push_back(at);
        given.scope.push_back(at);
        given.scope_kind.push_back(CppScope::file);
    }

    add_receiver_scopes(f, intern);
    keep_attributes();
    Rows rows(scratch_);
    rows.macros = macros;
    find_routes();
    f.partial = routes_partial_; // a bound cut the file's routes
    if (f.language == "cpp") {
        std::erase_if(defs_, [&](const RawDef& d) { // facts.scm has the macro's use
            return callable(d.kind) &&
                   (cpp_macro_use(d.name, source_) || cpp_befriended(d.name) || cpp_object(d.name));
        });
    }
    type_parameters_.index();
    drop_free_receivers();
    if (f.language == "ruby") {
        find_factories(f);
    }
    title_tests();
    keep_provided();
    keep_defs(rows, f.language == "c" || f.language == "cpp");
    add_defs(f, intern, rows);
    if (std::ranges::all_of(f.defs.block, [](Span s) { return s.empty(); })) {
        f.defs.block.clear(); // absent: no item is in a block
    }
    for (auto* names : {&f.defs.receiver, &f.defs.parameters}) {
        if (std::ranges::all_of(*names, [](StrRef s) { return s.length == 0; })) {
            names->clear(); // absent: no definition has one
        }
    }
    if (extents != nullptr) {
        add_extents(f, rows, *extents);
    }
    link_routes(f, rows);
    mark_scopes(file_scopes_, Visibility::file, f.defs);
    mark_scopes(global_scopes_, Visibility::global, f.defs);

    add_parameters(f, params_, intern, source_, scratch_);

    add_refs(f, intern, receivers, rows);
    if (f.language == "ruby") {
        name_described(f, described());
    }
    limit_bindings(f, rows.def_nodes, rows.ref_nodes,
                   bindings_into(f, source_, receivers, rows.member_rows, rows.ref_nodes,
                                 rows.receivers_at, intern));
    hide_untyped_locals(f, intern, rows);
    own_attributes(f, intern, rows);
    drop_local_writes(f, rows);
    add_imports(f, intern);

    add_tests(f, intern, rows);
    std::ranges::sort(literals_, {}, [](const RawLiteral& l) { return span_key(l.node); });
    PythonDeclarations python(source_);
    const auto bodies = outer_bodies(f, rows.def_nodes);
    // Most values are given in a function: no need to climb out of it for each.
    const auto inside = [&](TSNode node) {
        const auto at = ts_node_start_byte(node);
        const auto after = std::ranges::upper_bound(bodies, at, {}, &Span::begin);
        return after != bodies.begin() && at < std::prev(after)->end;
    };
    for (const auto& l : literals_) {
        // `__all__.append(..)` in a function says `global` of nothing.
        const bool bound = l.label == kGivenValue && l.text != "__all__";
        const auto label =
            f.language == "python" && bound ? python.given(l.node, inside(l.node)) : l.label;
        if (label.empty()) {
            continue;
        }
        f.literals.label.push_back(intern(label));
        f.literals.value.push_back(intern(unquote(l.text)));
        f.literals.range.push_back(range_of(l.node));
    }
    return f;
}

} // namespace ulsp::analysis::extract::detail
