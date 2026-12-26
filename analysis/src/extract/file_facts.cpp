#include "analysis/extract/file_facts.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/parse/injections.hpp"
#include "analysis/parse/locals.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/time_limit.hpp"
#include "analysis/types/annotate.hpp"
#include "code_spans.hpp"
#include "collector.hpp"
#include "cpp_scopes.hpp"
#include "rust_attributes.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract {
namespace {

core::Cancelled cancelled() {
    return {"extract::extract_file_facts", "stop requested during extraction",
            "none: the job was superseded or cancelled"};
}

// A pass-through item may itself be inside another macro's token tree: the outer call
// has to be read before the inner one is visible. Each re-parse opens one level.
constexpr int kMaxMacroLevels = 16;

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

void snippets_into(FileFacts& facts, std::vector<std::pair<Span, std::string_view>> snippets) {
    std::ranges::sort(snippets, {}, [](const auto& s) { return s.first.begin; });
    std::map<std::string_view, StrRef> ids;
    for (const auto& [span, language] : snippets) {
        const auto [id, added] = ids.try_emplace(language);
        if (added) {
            id->second = {.offset = static_cast<std::uint32_t>(facts.strings.size()),
                          .length = static_cast<std::uint32_t>(language.size())};
            facts.strings += language;
        }
        facts.snippets.push_back(span);
        facts.snippet_languages.push_back(id->second);
    }
}

} // namespace

core::Result<FileFacts> extract_from_tree(const parse::Language& language, const TSTree* tree,
                                          std::string_view bytes, const ExtractContext& context) {
    const TSNode root = ts_tree_root_node(tree);
    // For every parse::parent_of() below, on this thread. Not const: they
    // move its cursor, through the thread's pointer to it.
    parse::ParentCache parents;
    detail::Collector collector(bytes, context.scratch);
    Status status;
    run_language(language, root, bytes, context, collector, status);

    // Injected trees are parsed over the host text, so their nodes carry host
    // offsets; they must outlive finalize(), which reads their nodes.
    std::vector<parse::TreeHandle> injected;
    std::vector<std::pair<Span, std::string_view>> snippets;
    const parse::Queries queries = language.queries();
    const auto* injections = queries.injections();
    if (injections != nullptr && context.registry != nullptr && !status.cancelled) {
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
            for (const auto& range : region.ranges) {
                snippets.push_back({{range.start_byte, range.end_byte}, guest->id()});
            }
            run_language(*guest, ts_tree_root_node(injected.back().get()), bytes, context,
                         collector, status);
        }
    }
    // Items a Rust macro passes through are tokens in the host tree: no item query
    // matches inside a token_tree. Parse that text again as Rust items, over the host
    // bytes, so its nodes carry host offsets and become ordinary def rows.
    std::vector<detail::RustItemRange> rust_items;
    std::optional<detail::RustMacroBindings> rust_bindings;
    if (language.id() == "rust" && !status.cancelled) {
        rust_bindings.emplace(root, bytes, context.stop);
        // Parsed trees stay alive in `injected`: their nodes carry host offsets, and
        // finalize() reads them. Each level's ranges are discovered from the tree that
        // was just parsed, so a nested pass-through call is seen too.
        std::vector<std::pair<TSNode, Span>> roots{{root, {}}};
        for (int level = 0; level < kMaxMacroLevels && !status.cancelled && !roots.empty();
             ++level) {
            std::vector<std::pair<TSNode, Span>> next;
            for (const auto& [from, host_block] : roots) {
                for (auto item : detail::rust_item_ranges(from, bytes, *rust_bindings)) {
                    if (item.block.empty()) {
                        item.block = host_block;
                    }
                    rust_items.push_back(item);
                    const TSRange range{{0, 0}, {0, 0}, item.tokens.begin, item.tokens.end};
                    auto parsed = parse::parse({.language = language.ts_language(),
                                                .bytes = bytes,
                                                .old_tree = nullptr,
                                                .included_ranges = {&range, 1}},
                                               context.stop);
                    if (!parsed) {
                        return core::fail(cancelled());
                    }
                    injected.push_back(std::move(parsed).value());
                    const TSNode parsed_root = ts_tree_root_node(injected.back().get());
                    next.push_back({parsed_root, item.block});
                    run_language(language, parsed_root, bytes, context, collector, status);
                }
            }
            roots = std::move(next);
        }
    }
    if (status.cancelled || context.stop.stop_requested()) {
        return core::fail(cancelled());
    }
    const bool c_family = language.id() == "cpp" || language.id() == "c";
    const auto macros =
        c_family ? parse::prefix_macros(bytes) : std::vector<parse::MacroSpan>{}; // not in the tree
    FileFacts facts;
    try {
        facts = std::move(collector).finalize(std::string(language.id()),
                                              language.rules().receivers, macros);
    } catch (const core::Cancelled&) {
        return core::fail(cancelled()); // parse::TimeLimit
    }
    facts.partial = facts.partial || status.partial;
    facts.syntax_errors = ts_node_has_error(root);
    // A separately parsed payload has no host ancestors. Restore the invocation's
    // lexical block only where it is narrower than the definition's own block.
    std::ranges::sort(rust_items, [](const auto& a, const auto& b) {
        return std::tie(a.tokens.begin, b.tokens.end) < std::tie(b.tokens.begin, a.tokens.end);
    });
    std::vector<std::size_t> enclosing;
    std::size_t next_item = 0;
    for (std::size_t d = 0; d < facts.defs.size() && !rust_items.empty(); ++d) {
        const auto at = facts.defs.range[d].bytes.begin;
        while (next_item < rust_items.size() && rust_items[next_item].tokens.begin <= at) {
            while (!enclosing.empty() &&
                   rust_items[enclosing.back()].tokens.end <= rust_items[next_item].tokens.begin) {
                enclosing.pop_back();
            }
            enclosing.push_back(next_item++);
        }
        while (!enclosing.empty() && rust_items[enclosing.back()].tokens.end <= at) {
            enclosing.pop_back();
        }
        if (!enclosing.empty()) {
            const auto block = rust_items[enclosing.back()].block;
            if (!block.empty() && facts.defs.block.empty()) {
                facts.defs.block.resize(facts.defs.size());
            }
            if (!block.empty() &&
                (facts.defs.block[d].empty() || block.begin > facts.defs.block[d].begin)) {
                facts.defs.block[d] = block;
            }
        }
    }
    // Only uncertain payloads reach lookup. Known calls pay no per-definition scan.
    for (const auto& item : rust_items) {
        if (!item.known) {
            facts.macro_items.push_back(item.tokens);
            facts.macro_item_names.push_back({static_cast<std::uint32_t>(facts.strings.size()),
                                              static_cast<std::uint32_t>(item.macro.size())});
            facts.strings += item.macro;
        }
    }
    // Ranges are discovered level by level, so restore source order for lookup.
    // Stable order of equally starting spans is immaterial: they name the same call.
    std::vector<std::size_t> order(facts.macro_items.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::ranges::sort(order, {}, [&](auto i) { return facts.macro_items[i].begin; });
    const auto spans = facts.macro_items;
    const auto names = facts.macro_item_names;
    for (std::size_t i = 0; i < order.size(); ++i) {
        facts.macro_items[i] = spans[order[i]];
        facts.macro_item_names[i] = names[order[i]];
    }
    if (c_family &&
        !detail::cpp_scopes_into(facts, root, bytes, macros, context.stop, context.scratch)) {
        return core::fail(cancelled());
    }
    if (facts.language == "rust") {
        detail::rust_macro_blocks_into(facts, root, bytes, context.scratch, rust_items);
    }
    if (context.words != nullptr) {
        std::vector<Span> guests;
        guests.reserve(snippets.size());
        for (const auto& [span, guest] : snippets) {
            guests.push_back(span);
        }
        std::ranges::sort(guests, {}, &Span::begin);
        *context.words = code_words(facts, root, bytes, guests);
    }
    if (facts.language == "markdown") {
        snippets_into(facts, std::move(snippets));
    }
    if (facts.language == "markdown" &&
        !detail::code_spans_into(facts, root, bytes, context.stop, context.scratch)) {
        return core::fail(cancelled());
    }
    // Tier 3, for a language with type rules: receiver and definition types.
    if (const auto* index = language.type_rules()) {
        const auto inferred = types::infer(*index, root, bytes,
                                           {.budget = types::kDefaultBudget, .stop = context.stop});
        if (context.stop.stop_requested() || parse::TimeLimit::reached()) {
            return core::fail(cancelled());
        }
        types::annotate(*inferred, facts, root, bytes);
    }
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

std::string_view FileFacts::language_at(std::uint32_t at) const {
    const auto next = std::ranges::upper_bound(snippets, at, {}, &Span::begin);
    if (next == snippets.begin() || std::prev(next)->end <= at) {
        return language;
    }
    return str(snippet_languages[static_cast<std::size_t>(next - snippets.begin() - 1)]);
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

bool is_member(const FileFacts& facts, std::uint32_t def) {
    const auto kind = facts.defs.kind[def];
    if (kind == DefKind::method || kind == DefKind::field) {
        return true;
    }
    // Ruby's is seen from every scope in its class; a document may well quote Ruby.
    if (kind != DefKind::constant || facts.language == "ruby" || facts.language == "markdown") {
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
            !sees(scope) || (!r.empty() && (offset < r.begin || offset >= r.end))) {
            continue;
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
           v(cpp->argument_call) + v(cpp->argument_type) + v(cpp->arity.call) +
           v(cpp->arity.passed) + v(cpp->arity.function) + v(cpp->arity.least) +
           v(cpp->arity.most) + v(cpp->arity.parameters) + v(cpp->arity.shape) + v(cpp->angled) +
           v(bindings.at) + v(bindings.region) + v(code_spans->text) + v(code_spans->line) +
           v(code_spans->section) + v(macro_blocks) + v(macro_names) + v(macro_items) +
           v(macro_item_names) + v(snippets) + v(snippet_languages) +
           (cpp.allocated() ? sizeof(CppFacts) : 0) +
           (namespace_directives.allocated() ? sizeof(NamespaceDirectives) : 0) +
           (namespace_aliases.allocated() ? sizeof(NamespaceAliases) : 0) +
           (routes.allocated() ? sizeof(Routes) : 0) +
           (code_spans.allocated() ? sizeof(CodeSpans) : 0);
}

} // namespace ulsp::analysis::extract
