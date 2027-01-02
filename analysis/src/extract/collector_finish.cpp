// From what the queries matched to the facts of the file: the order in which its parts are made.
#include "analysis/extract/python_names.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "argument_counts.hpp"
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
#include "lua_handed.hpp"
#include "python_values.hpp"
#include "scala_imports.hpp"

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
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

void Collector::add_macro_call(TSNode name) {
    refs_.push_back({.context = RefContext::macro, .name = name});
}

void Collector::add_value(std::string_view label, TSNode name, std::string_view text) {
    if (label == kPostponed) {
        postponed_ = true;
        return;
    }
    literals_.push_back(
        {label, name, std::string(text.empty() ? parse::node_text(name, source_) : text)});
}

/// What is kReadBetween of a Python file whose other literals are all there, in the order of the
/// text among them.
static void add_reads_between(FileFacts& f, Interner& intern) {
    const auto reads = read_between(f);
    if (reads.empty()) {
        return;
    }
    auto& said = f.literals;
    std::vector<std::tuple<std::uint32_t, std::uint32_t, StrRef, StrRef, Range>> rows;
    const auto add = [&](StrRef label, StrRef value, const Range& at) {
        rows.emplace_back(at.bytes.begin, at.bytes.end, label, value, at);
    };
    for (std::size_t k = 0; k < said.size(); ++k) {
        add(said.label[k], said.value[k], said.range[k]);
    }
    for (const auto& read : reads) {
        add(intern(kReadBetween), read.name, read.at);
    }
    std::ranges::stable_sort(
        rows, {}, [](const auto& row) { return std::pair(std::get<0>(row), std::get<1>(row)); });
    said = {};
    for (const auto& [begin, end, label, value, at] : rows) {
        said.label.push_back(label);
        said.value.push_back(value);
        said.range.push_back(at);
    }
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

/// Clojure, Erlang, Perl: no function stands in its module, so `cache:start()` in `-module(cache)`
/// is a call of this file's `start` as a bare one is. Which of two packages in one file has it is
/// not in the facts. What stands in the block of `package Till {}` is found there.
void Collector::drop_own_module() {
    std::pmr::unordered_set<std::string_view> modules(scratch_);
    for (const RawDef& d : defs_) {
        if (d.kind == DefKind::module && ts_node_is_null(child_of_type(d.node, "block"))) {
            modules.insert(parse::node_text(d.name, source_));
        }
    }
    for (RawRef& r : refs_) {
        if (ts_node_is_null(r.owner) || !modules.contains(parse::node_text(r.owner, source_))) {
            continue;
        }
        if (modules.size() == 1) {
            r.owner = {};
        } else {
            r.receiver = "?";
        }
    }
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
    if (f.language == "clojure" || f.language == "erlang" || f.language == "perl") {
        drop_own_module();
    }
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
    if ((f.language == "lua" || f.language == "luau") && !rows.def_nodes.empty()) {
        mark_handed(f, ts_tree_root_node(rows.def_nodes.front().tree), source_);
    }

    add_tests(f, intern, rows);
    std::ranges::sort(literals_, {}, [](const RawLiteral& l) { return span_key(l.node); });
    for (const auto& l : literals_) {
        f.literals.label.push_back(intern(l.label));
        f.literals.value.push_back(intern(unquote(l.text)));
        f.literals.range.push_back(range_of(l.node));
    }
    if (f.language == "python") {
        add_reads_between(f, intern);
    }
    return f;
}

} // namespace ulsp::analysis::extract::detail
