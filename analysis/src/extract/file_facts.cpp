#include "analysis/extract/file_facts.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/def_extents.hpp"
#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/injections.hpp"
#include "analysis/parse/locals.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/time_limit.hpp"
#include "analysis/types/annotate.hpp"
#include "code_spans.hpp"
#include "collector.hpp"
#include "cpp_scopes.hpp"
#include "framework_runs.hpp"
#include "refs_rows.hpp"
#include "rust_attributes.hpp"
#include "rust_given_items.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract {
namespace {

core::Cancelled cancelled() {
    return {"extract::extract_file_facts", "stop requested during extraction",
            "none: the job was superseded or cancelled"};
}

struct Status {
    bool partial = false;
    bool cancelled = false;

    void fold(const parse::RunResult& r) {
        partial = partial || r.exceeded_match_limit;
        cancelled = cancelled || r.cancelled;
    }
};

// Runs one language's queries (locals, tags, facts) over one tree into `out`.
void run_language(const parse::Language& language, TSNode root, std::string_view source,
                  const ExtractContext& context, detail::Collector& out, Status& status) {
    const auto& rules = language.rules();
    parse::RunOptions options{
        .match_limit = rules.match_limit, .stop = context.stop, .locals = nullptr};

    const parse::Queries queries = language.queries();
    std::optional<parse::LocalsIndex> locals;
    if (const auto* q = queries.locals()) {
        parse::RunResult r;
        locals.emplace(parse::LocalsIndex::build(*q, root, source, options, r));
        status.fold(r);
        options.locals = &*locals;
    }
    if (status.cancelled) {
        return;
    }
    const auto& query = queries.extraction();
    const auto roles = detail::roles_for(query, context.scratch);
    options.match_limit = 2 * rules.match_limit; // tags.scm's matches and the facts query's
    // The root's type below the root: only an error recovery puts it there.
    bool root_type_nested = false;
    std::pmr::vector<TSNode> type_parameters(context.scratch);
    status.fold(parse::run_query(query, root, source, options, [&](const parse::Match& m) {
        if (m.pattern == queries.root_sentinel()) {
            root_type_nested = root_type_nested || !ts_node_eq(m.captures.front().node, root);
            return;
        }
        if (queries.type_parameters(m.pattern)) {
            type_parameters.push_back(m.captures.front().node);
            return;
        }
        out.add(query, m, roles, rules, queries.from_rules(m.pattern));
    }));
    if (const auto* rooted = queries.rooted(); rooted != nullptr && !status.cancelled) {
        const auto rooted_roles = detail::roles_for(*rooted, context.scratch);
        if (!root_type_nested) {
            options.max_start_depth = 0;
        }
        status.fold(parse::run_query(*rooted, root, source, options, [&](const parse::Match& m) {
            out.add(*rooted, m, rooted_roles, rules, queries.rooted_from_rules(m.pattern));
        }));
    }
    if (const auto* routes = status.cancelled ? nullptr : queries.routes(source);
        routes != nullptr) {
        const auto route_roles = detail::roles_for(*routes, context.scratch);
        const parse::RunOptions whole{
            .match_limit = rules.match_limit, .stop = context.stop, .locals = nullptr};
        status.fold(parse::run_query(*routes, root, source, whole, [&](const parse::Match& m) {
            out.add(*routes, m, route_roles, rules, true);
        }));
    }
    out.join_import_parts();
    if (const auto* q = queries.scope_query(); !locals && q != nullptr && out.asks_for_locals()) {
        // A route's handler is named in this file: it may be a parameter. Most
        // files have no route, and pay for no run of this query.
        parse::RunResult r;
        const parse::RunOptions whole{
            .match_limit = rules.match_limit, .stop = context.stop, .locals = nullptr};
        locals.emplace(parse::LocalsIndex::build(*q, root, source, whole, r));
        status.fold(r);
    }
    if (locals) {
        out.find_locals(*locals);
    }
    if (!status.cancelled) {
        out.find_type_parameters(type_parameters, language.id());
    }
}

/// Which names Tier 3 has to know a framework by.
types::Provided provided_in(const FileFacts& facts) {
    types::Provided out;
    if (facts.tests.size() == 0) {
        return out; // no test of a framework, and nothing a test is handed
    }
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.str(facts.refs.receiver[r]) == kProvided) {
            out.parameters.push_back(facts.refs.range[r].bytes.begin);
        }
    }
    for (std::uint32_t t = 0; t < facts.tests.size(); ++t) {
        if (provides(facts.tests.kind[t]) && facts.tests.def[t] != kNone) {
            out.providers.push_back(facts.defs.name_range[facts.tests.def[t]].bytes.begin);
        }
    }
    std::ranges::sort(out.parameters);
    std::ranges::sort(out.providers);
    return out;
}

} // namespace

core::Result<FileFacts> extract_from_tree(const parse::Language& language, const TSTree* tree,
                                          std::string_view bytes, const ExtractContext& context) {
    TSNode root = ts_tree_root_node(tree);
    std::optional<detail::RustGivenItems> given;
    if (language.id() == "rust") {
        auto read = detail::RustGivenItems::read(language.ts_language(), root, bytes, context.stop);
        if (!read) {
            return core::fail(cancelled());
        }
        if (!read.value().empty()) {
            root = given.emplace(std::move(read).value()).root();
        }
    }
    // For every parse::parent_of() below, on this thread. Not const: they
    // move its cursor, through the thread's pointer to it.
    parse::ParentCache parents;
    detail::Collector collector(bytes, context.scratch);
    Status status;
    run_language(language, root, bytes, context, collector, status);
    if (given) {
        std::ranges::for_each(given->names(), [&](TSNode name) { collector.add_macro_call(name); });
    }

    // Injected trees are parsed over the host text, so their nodes carry host
    // offsets; they must outlive finalize(), which reads their nodes.
    std::vector<parse::TreeHandle> injected;
    std::vector<Span> guests;
    const parse::Queries queries = language.queries();
    const auto* injections = queries.injections();
    // Before the search for them: the walk goes by every node, and tells whether there is any.
    const bool page = is_page(language.id());
    const bool walked = (context.words != nullptr || context.prose != nullptr) &&
                        (!page || language.id() == "php"); // of a page nothing is prose alone
    auto embedded = queries.injection_nodes();
    std::vector<Prose> prose;
    if (walked && !status.cancelled) {
        prose = find_prose(root, bytes, page, embedded ? &*embedded : nullptr);
    }
    const bool none = walked && embedded && !embedded->may_hold();
    if (injections != nullptr && context.registry != nullptr && !status.cancelled && !none) {
        const parse::RunOptions options{
            .match_limit = language.rules().match_limit, .stop = context.stop, .locals = nullptr};
        auto scan = parse::find_injections(*injections, root, bytes, options);
        status.fold(scan.run);
        for (const auto& region : scan.regions) {
            const auto* guest = context.registry->find_by_name(region.language_name);
            if (guest == nullptr || status.cancelled) {
                continue;
            }
            auto parsed = parse::parse({.language = guest->ts_language(),
                                        .bytes = bytes,
                                        .old_tree = nullptr,
                                        .included_ranges = region.ranges},
                                       context.stop);
            if (!parsed) {
                return core::fail(cancelled());
            }
            injected.push_back(std::move(parsed).value());
            if (context.extents != nullptr &&
                ts_node_has_error(ts_tree_root_node(injected.back().get()))) {
                ++context.extents->broken_guests;
            }
            for (const auto& range : region.ranges) {
                guests.push_back({range.start_byte, range.end_byte});
            }
            collector.enter(region, guest->id(), language.id() == kDocument);
            run_language(*guest, ts_tree_root_node(injected.back().get()), bytes, context,
                         collector, status);
        }
    }
    if (status.cancelled || context.stop.stop_requested()) {
        return core::fail(cancelled());
    }
    const bool c_family = language.id() == "cpp" || language.id() == "c";
    const auto macros = parse::unseen_macros(language.ts_language(), bytes); // not in the tree
    const auto described =
        language.id() == "ruby" ? collector.described() : std::vector<detail::Described>{};
    FileFacts facts;
    try {
        facts = std::move(collector).finalize(std::string(language.id()),
                                              language.rules().receivers, macros, context.extents);
    } catch (const core::Cancelled&) {
        return core::fail(cancelled()); // parse::TimeLimit
    }
    facts.partial = facts.partial || status.partial;
    facts.syntax_errors = ts_node_has_error(root);
    if (c_family &&
        !detail::cpp_scopes_into(facts, root, bytes, macros, context.stop, context.scratch)) {
        return core::fail(cancelled());
    }
    if (facts.language == "rust") {
        detail::rust_macro_blocks_into(facts, root, bytes, context.scratch);
    }
    if (given) {
        given->into(facts, bytes, context.scratch);
    }
    if (context.words != nullptr || context.prose != nullptr) {
        std::ranges::sort(guests, {}, &Span::begin);
        if (context.words != nullptr) {
            *context.words = code_words(facts, bytes, prose, guests);
        }
        // Rust's strings name what is in scope (`"{run}"`), so a map of it would be of comments
        // alone: too little for what it adds to an index, which ripgrep's has no room for.
        if (context.prose != nullptr && walked && facts.language != "rust") {
            *context.prose = encode_prose(prose, bytes, guests);
        }
    }
    if (facts.language == kDocument &&
        !detail::code_spans_into(facts, root, bytes, context.stop, context.scratch)) {
        return core::fail(cancelled());
    }
    // Tier 3, for a language with type rules: receiver and definition types.
    if (const auto* index = context.extents == nullptr ? language.type_rules() : nullptr) {
        const auto inferred = types::infer(*index, root, bytes,
                                           {.budget = types::kDefaultBudget,
                                            .stop = context.stop,
                                            .provided = provided_in(facts)});
        if (context.stop.stop_requested() || parse::TimeLimit::reached()) {
            return core::fail(cancelled());
        }
        types::annotate(*inferred, facts, root, bytes);
    }
    detail::type_subject(facts, described);
    detail::add_framework_runs(facts, language.rules().runs, root, bytes);
    // A key of an object that nothing says the type of is no reference.
    detail::keep_named_refs(facts, [&facts](std::uint32_t r) {
        return facts.refs.receiver_type[r].length != 0 ||
               facts.str(facts.refs.receiver[r]) != kObjectOfKey;
    });
    return facts;
}

core::Result<FileFacts> extract_file_facts(const parse::Language& language, std::string_view bytes,
                                           const ExtractContext& context) {
    if (const auto reason = classify(bytes, context.skip); reason != SkipReason::none) {
        FileFacts facts;
        facts.language = std::string(language.id());
        facts.unparsed = true;
        facts.skip = reason;
        return facts;
    }
    auto tree = parse::parse({.language = language.ts_language(),
                              .bytes = bytes,
                              .old_tree = nullptr,
                              .included_ranges = {}},
                             context.stop);
    if (!tree) {
        return core::fail(cancelled());
    }
    return extract_from_tree(language, tree.value().get(), bytes, context);
}

const std::uint32_t* Refs::keyword_owner(std::uint32_t ref) const noexcept {
    const auto label = std::ranges::lower_bound(keyword_labels, ref);
    if (label == keyword_labels.end() || *label != ref) {
        return nullptr;
    }
    return &keyword_calls[static_cast<std::size_t>(label - keyword_labels.begin())];
}

/// The row of FileFacts::snippets that holds byte `at`, or kNone.
static std::uint32_t snippet_row(const FileFacts& facts, std::uint32_t at) {
    const auto& all = facts.snippets;
    const auto next = std::ranges::upper_bound(all, at, {}, &Span::begin);
    return next == all.begin() || std::prev(next)->end <= at
               ? kNone
               : static_cast<std::uint32_t>(next - all.begin() - 1);
}

std::string_view FileFacts::language_at(std::uint32_t at) const {
    const auto row = snippet_row(*this, at);
    return row == kNone ? std::string_view(language) : str(snippet_languages[row]);
}

std::uint32_t FileFacts::quoted_at(std::uint32_t at) const {
    const auto row = snippets.empty() || language == kDocument ? kNone : snippet_row(*this, at);
    return row == kNone ? kNone : snippet_languages[row].offset;
}

Span FileFacts::quote_around(std::uint32_t at) const {
    return quoted_at(at) == kNone ? Span{} : snippets[snippet_row(*this, at)];
}

std::uint32_t GivenItems::around(std::uint32_t at) const {
    const auto next = std::ranges::upper_bound(text, at, {}, &Span::begin);
    auto call = next == text.begin() ? kNone : static_cast<std::uint32_t>(next - text.begin() - 1);
    while (call != kNone && text[call].end <= at) {
        call = outer[call];
    }
    return call;
}

std::uint32_t definition_at(const FileFacts& facts, std::uint32_t at) {
    const auto& defs = facts.defs;
    const auto next =
        std::ranges::upper_bound(defs.range, at, {}, [](const Range& r) { return r.bytes.begin; });
    auto d = next == defs.range.begin() ? kNone
                                        : static_cast<std::uint32_t>(next - defs.range.begin() - 1);
    while (d != kNone && defs.range[d].bytes.end <= at) {
        d = defs.parent[d];
    }
    return d;
}

bool in_class(const FileFacts& facts, std::uint32_t def) {
    const auto parent = facts.defs.parent[def];
    return parent != kNone && names_type(facts.defs.kind[parent]);
}

std::vector<std::uint32_t> titled_tests(const FileFacts& facts) {
    std::vector<std::uint32_t> out;
    for (std::uint32_t t = 0; t < facts.tests.size(); ++t) {
        if (facts.tests.kind[t] == TestKind::titled) {
            out.push_back(facts.tests.def[t]);
        }
    }
    std::ranges::sort(out);
    return out;
}

bool is_member(const FileFacts& facts, std::uint32_t def) {
    const auto kind = facts.defs.kind[def];
    if (kind == DefKind::method || kind == DefKind::field) {
        return true;
    }
    // Ruby's is seen from every scope in its class; a document may well quote Ruby.
    if (kind != DefKind::constant || facts.language == "ruby" || facts.language == kDocument) {
        return false;
    }
    if (in_class(facts, def)) {
        return true;
    }
    // A Rust `impl` and a Swift `extension` are no definition: their type is the
    // qualifier, and the definition around it, if any, is another.
    const auto parent = facts.defs.parent[def];
    const auto name = facts.str(facts.defs.name[def]);
    auto owner = facts.str(facts.defs.qualified_name[def]);
    owner.remove_suffix(name.size());
    owner = owner.substr(0, owner.find_last_not_of(".:\\") + 1);
    return owner !=
           (parent == kNone ? std::string_view{} : facts.str(facts.defs.qualified_name[parent]));
}

std::uint32_t FileFacts::parameter(std::uint32_t owner, std::string_view name) const noexcept {
    const auto [first, last] = std::ranges::equal_range(params.owner, owner);
    for (auto it = first; it != last; ++it) {
        const auto p = static_cast<std::uint32_t>(it - params.owner.begin());
        if (str(params.name[p]) == name) {
            return p;
        }
    }
    return kNone;
}

VisibleBinding FileFacts::binding_at(std::span<const std::uint32_t> rows, std::uint32_t enclosing,
                                     std::uint32_t offset) const {
    const auto region = [&](std::uint32_t row) {
        return bindings.region.empty() ? Span{} : bindings.region[row];
    };
    const auto program = quoted_at(offset);
    const auto sees = [&](std::uint32_t scope) {
        auto p = enclosing;
        while (p != scope && p != kNone) {
            p = defs.parent[p];
        }
        return p == scope;
    };
    // Where a name is declared twice in one function, the innermost block or
    // closure around the use has it.
    const auto width = [&](std::uint32_t row) {
        const auto r = region(row);
        return r.empty() ? kNone : r.end - r.begin;
    };
    std::uint32_t best = kNone; // set by the first visible row: any depth is over -1
    int best_depth = -1;
    bool ambiguous = false;
    for (const auto row : rows) {
        const auto scope = bindings.scope[row];
        if (const auto r = region(row);
            !sees(scope) || (!r.empty() && (offset < r.begin || offset >= r.end)) ||
            (program != kNone && (r.empty() || quoted_at(r.begin) != program))) {
            continue; // around a quoted program there are no variables of its own
        }
        int depth = 0;
        for (auto p = scope; p != kNone; p = defs.parent[p]) {
            ++depth;
        }
        if (depth > best_depth || (depth == best_depth && width(row) < width(best))) {
            best = row;
            best_depth = depth;
            ambiguous = false;
        } else if (depth == best_depth && width(row) == width(best) &&
                   str(bindings.type[row]) != str(bindings.type[best])) {
            // One block assigns the name values of different types: which one
            // the use sees is not known here.
            ambiguous = true;
        }
    }
    if (best == kNone) {
        return {};
    }
    const bool untyped = ambiguous || bindings.type[best].length == 0;
    return {.row = untyped ? std::nullopt : std::optional(best), .visible = true};
}

std::size_t FileFacts::memory_bytes() const noexcept {
    auto v = [](const auto& vec) {
        return vec.capacity() * sizeof(typename std::decay_t<decltype(vec)>::value_type);
    };
    return language.capacity() + package.capacity() + strings.capacity() + v(defs.kind) +
           v(defs.name) + v(defs.qualified_name) + v(defs.range) + v(defs.name_range) +
           v(defs.signature) + v(defs.doc) + v(defs.visibility) + v(defs.modifiers) +
           v(defs.parent) + v(defs.ordinal) + v(defs.type) + v(defs.parameters) + v(defs.block) +
           v(defs.receiver) + v(params.owner) + v(params.name) + v(params.span) +
           v(params.keyword) + v(refs.context) + v(refs.name) + v(refs.range) + v(refs.enclosing) +
           v(refs.keyword_calls) + v(refs.keyword_labels) + v(refs.receiver) +
           v(refs.receiver_is_path) + v(refs.receiver_type) + v(refs.receiver_via) +
           v(refs.guarded) + v(refs.mixin) + v(imports.spec) + v(imports.range) +
           v(imports.first_bound) + v(imports.bound_count) + v(imports.bound_names) +
           v(imports.reexport) + v(imports.conditional) + v(imports.restriction) +
           v(imports.visible) + v(imports.bound_visible) + v(imports.exported_names) +
           v(imports.project_wide) + v(namespace_directives->name) +
           v(namespace_directives->statement) + v(namespace_directives->scope) + v(literals.label) +
           v(literals.value) + v(literals.range) + v(tests.kind) + v(tests.name) + v(tests.range) +
           v(tests.def) + v(routes->def) + v(routes->handler) + v(routes->controller) +
           v(routes->action) + v(routes->exact) + v(bindings.name) + v(bindings.type) +
           v(bindings.scope) + v(namespace_directives->scope_kind) + v(namespace_aliases->name) +
           v(namespace_aliases->target) + v(namespace_aliases->statement) +
           v(namespace_aliases->scope) + v(namespace_aliases->scope_kind) + v(cpp->usings.path) +
           v(cpp->usings.statement) + v(cpp->usings.scope) + v(cpp->usings.scope_kind) +
           v(cpp->usings.enumerators) + v(cpp->hidden.name) + v(cpp->hidden.at) +
           v(cpp->hidden.scope) + v(cpp->hidden.scope_kind) + v(cpp->hidden.type) + v(cpp->macro) +
           v(cpp->macro_at) + v(cpp->macro_form) + v(cpp->macro_def) + v(cpp->macro_makes) +
           v(cpp->handed.macro) + v(cpp->handed.argument) + v(cpp->handed.to) +
           v(cpp->handed.index) + v(cpp->given.ref) + v(cpp->given.to) + v(cpp->given.index) +
           v(cpp->conditionals) + v(cpp->condition) + v(cpp->inline_namespaces) +
           v(cpp->argument_call) + v(cpp->argument_type) + v(arity->call) + v(arity->passed) +
           v(arity->function) + v(arity->least) + v(arity->most) + v(arity->parameters) +
           v(arity->bare) + v(arity->shape) + v(cpp->angled) + v(bindings.at) + v(bindings.region) +
           v(code_spans->text) + v(code_spans->line) + v(code_spans->section) + v(macro_blocks) +
           v(macro_names) + v(given->text) + v(given->macro) + v(given->outer) + v(snippets) +
           v(snippet_languages) + (cpp.allocated() ? sizeof(CppFacts) : 0) +
           (arity.allocated() ? sizeof(Arity) : 0) +
           (namespace_directives.allocated() ? sizeof(NamespaceDirectives) : 0) +
           (namespace_aliases.allocated() ? sizeof(NamespaceAliases) : 0) +
           (routes.allocated() ? sizeof(Routes) : 0) +
           (given.allocated() ? sizeof(GivenItems) : 0) +
           (code_spans.allocated() ? sizeof(CodeSpans) : 0);
}

} // namespace ulsp::analysis::extract
