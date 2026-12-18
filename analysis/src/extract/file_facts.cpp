#include "analysis/extract/file_facts.hpp"

#include "analysis/parse/injections.hpp"
#include "analysis/parse/locals.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/types/annotate.hpp"
#include "code_spans.hpp"
#include "collector.hpp"
#include "cpp_arity.hpp"
#include "cpp_scopes.hpp"
#include "interner.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

namespace ulsp::analysis::extract {
namespace {

void member_aliases(FileFacts& facts, TSNode root, std::string_view source,
                    std::pmr::memory_resource* scratch) {
    detail::Interner intern(facts.strings, scratch);
    parse::TreeCursor cursor(root);
    bool more = true;
    while (more) {
        const auto node = cursor.node();
        const std::string_view kind(ts_node_type(node));
        if ((kind == "alias_declaration" || kind == "type_definition") &&
            !ts_node_has_error(node)) {
            const auto target = ts_node_child_by_field_name(node, "type", 4);
            const auto parent = ts_node_parent(node);
            if (!ts_node_is_null(target) && kind == "alias_declaration" &&
                (std::string_view(ts_node_type(parent)) == "translation_unit" ||
                 (std::string_view(ts_node_type(parent)) == "declaration_list" &&
                  std::string_view(ts_node_type(ts_node_parent(parent))) ==
                      "namespace_definition"))) {
                const auto name = ts_node_child_by_field_name(node, "name", 4);
                for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
                    if (!ts_node_is_null(name) &&
                        facts.defs.name_range[d].bytes.begin == ts_node_start_byte(name)) {
                        auto& cpp = facts.cpp.edit();
                        cpp.member_alias_owner.push_back(d);
                        cpp.member_alias_name.push_back(intern(parse::node_text(name, source)));
                        cpp.member_alias_target.push_back(intern(parse::node_text(target, source)));
                        break;
                    }
                }
            }
            if (!ts_node_is_null(target) &&
                std::string_view(ts_node_type(parent)) == "field_declaration_list") {
                const auto owner_node = ts_node_parent(parent);
                const auto owner_name = ts_node_child_by_field_name(owner_node, "name", 4);
                for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
                    if (!ts_node_is_null(owner_name) &&
                        facts.defs.name_range[d].bytes.begin == ts_node_start_byte(owner_name)) {
                        for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
                            const char* field = ts_node_field_name_for_child(node, i);
                            if (field == nullptr ||
                                std::string_view(field) !=
                                    (kind == "alias_declaration" ? "name" : "declarator")) {
                                continue;
                            }
                            const auto declarator = ts_node_child(node, i);
                            auto name = declarator;
                            while (!ts_node_is_null(name) &&
                                   std::string_view(ts_node_type(name)) != "type_identifier") {
                                auto inner = ts_node_child_by_field_name(name, "declarator", 10);
                                for (std::uint32_t j = 0;
                                     ts_node_is_null(inner) && j < ts_node_named_child_count(name);
                                     ++j) {
                                    const auto child = ts_node_named_child(name, j);
                                    const std::string_view child_kind(ts_node_type(child));
                                    if (child_kind.ends_with("declarator") ||
                                        child_kind == "type_identifier") {
                                        inner = child;
                                    }
                                }
                                name = inner;
                            }
                            if (ts_node_is_null(name)) {
                                continue;
                            }
                            std::string spelling(parse::node_text(target, source));
                            if (kind == "type_definition") {
                                auto begin = ts_node_start_byte(node) + 7; // skip `typedef`
                                const auto end = ts_node_start_byte(target);
                                while (begin < end &&
                                       (source[begin] == ' ' || source[begin] == '\t' ||
                                        source[begin] == '\n' || source[begin] == '\r')) {
                                    ++begin;
                                }
                                spelling.insert(0, source.substr(begin, end - begin));
                                const auto after = ts_node_end_byte(target);
                                const auto first =
                                    ts_node_child_by_field_name(node, "declarator", 10);
                                auto suffix =
                                    source.substr(after, ts_node_start_byte(first) - after);
                                while (!suffix.empty() &&
                                       (suffix.back() == ' ' || suffix.back() == '\t' ||
                                        suffix.back() == '\n' || suffix.back() == '\r')) {
                                    suffix.remove_suffix(1);
                                }
                                spelling.append(suffix);
                            }
                            if (kind == "type_definition" && !ts_node_eq(name, declarator)) {
                                const auto text = parse::node_text(declarator, source);
                                const auto pos =
                                    ts_node_start_byte(name) - ts_node_start_byte(declarator);
                                spelling.append(text.substr(0, pos));
                                spelling.append(text.substr(pos + ts_node_end_byte(name) -
                                                            ts_node_start_byte(name)));
                                while (!spelling.empty() && spelling.back() == ' ') {
                                    spelling.pop_back();
                                }
                            }
                            auto& cpp = facts.cpp.edit();
                            cpp.member_alias_owner.push_back(d);
                            cpp.member_alias_name.push_back(intern(parse::node_text(name, source)));
                            cpp.member_alias_target.push_back(intern(spelling));
                        }
                        break;
                    }
                }
            }
        }
        if (ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                more = false;
                break;
            }
        }
    }
}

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
    status.fold(parse::run_query(query, root, source, options, [&](const parse::Match& m) {
        if (m.pattern == queries.root_sentinel()) {
            root_type_nested = root_type_nested || !ts_node_eq(m.captures.front().node, root);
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
    if (locals) {
        out.find_locals(*locals);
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
            run_language(*guest, ts_tree_root_node(injected.back().get()), bytes, context,
                         collector, status);
        }
    }
    if (status.cancelled || context.stop.stop_requested()) {
        return core::fail(cancelled());
    }
    FileFacts facts =
        std::move(collector).finalize(std::string(language.id()), language.rules().receivers);
    facts.partial = status.partial;
    facts.syntax_errors = ts_node_has_error(root);
    if (facts.language == "cpp" &&
        !detail::cpp_scopes_into(facts, root, bytes, context.stop, context.scratch)) {
        return core::fail(cancelled());
    }
    if (facts.language == "cpp") {
        member_aliases(facts, root, bytes, context.scratch);
    }
    if (facts.language == "c") {
        detail::c_functions_into(facts, root, bytes);
    }
    if (facts.language == "markdown" &&
        !detail::code_spans_into(facts, root, bytes, context.stop, context.scratch)) {
        return core::fail(cancelled());
    }
    // Tier 3, for a language with type rules: receiver and definition types.
    if (const auto* rules = types::builtin_type_rules(language.id())) {
        const auto inferred = types::infer(*rules, root, bytes,
                                           {.budget = types::kDefaultBudget, .stop = context.stop});
        if (context.stop.stop_requested()) {
            return core::fail(cancelled());
        }
        types::annotate(*inferred, facts);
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
           v(defs.parent) + v(defs.ordinal) + v(defs.type) + v(defs.static_parameters) +
           v(params.owner) + v(params.name) + v(params.span) + v(params.keyword) + v(refs.context) +
           v(refs.name) + v(refs.range) + v(refs.enclosing) + v(refs.keyword_calls) +
           v(refs.keyword_labels) + v(refs.receiver) + v(refs.receiver_is_path) +
           v(refs.receiver_type) + v(refs.receiver_via) + v(imports.spec) + v(imports.range) +
           v(imports.first_bound) + v(imports.bound_count) + v(imports.bound_names) +
           v(imports.reexport) + v(imports.visible_until) + v(namespace_directives.name) +
           v(namespace_directives.statement) + v(namespace_directives.scope) + v(literals.label) +
           v(literals.value) + v(literals.range) + v(tests.kind) + v(tests.name) + v(tests.range) +
           v(tests.def) + v(bindings.name) + v(bindings.type) + v(bindings.scope) +
           v(namespace_directives.scope_kind) + v(namespace_aliases.name) +
           v(namespace_aliases.target) + v(namespace_aliases.statement) +
           v(namespace_aliases.scope) + v(namespace_aliases.scope_kind) + v(cpp->usings.path) +
           v(cpp->usings.statement) + v(cpp->usings.scope) + v(cpp->usings.scope_kind) +
           v(cpp->usings.enumerators) + v(cpp->hidden.name) + v(cpp->hidden.at) +
           v(cpp->hidden.scope) + v(cpp->hidden.scope_kind) + v(cpp->macro) + v(cpp->macro_at) +
           v(cpp->conditionals) + v(cpp->condition) + v(cpp->inline_namespaces) +
           v(cpp->template_definition) + v(cpp->template_kinds) + v(cpp->template_parameter_owner) +
           v(cpp->template_parameter_index) + v(cpp->template_parameter_name) +
           v(cpp->template_default_owner) + v(cpp->template_default_parameter) +
           v(cpp->template_default_type) + v(cpp->member_alias_owner) + v(cpp->member_alias_name) +
           v(cpp->member_alias_target) + v(cpp->argument_call) + v(cpp->argument_type) +
           v(cpp->parameter_owner) + v(cpp->parameter_type) + v(cpp->arity.call) +
           v(cpp->arity.passed) + v(cpp->arity.function) + v(cpp->arity.least) +
           v(cpp->arity.most) + v(cpp->arity.parameters) + v(cpp->arity.shape) + v(cpp->angled) +
           v(bindings.at) + v(bindings.cpp_cv) + v(bindings.region) + v(code_spans.text) +
           v(code_spans.line) + v(code_spans.section) + (cpp.allocated() ? sizeof(CppFacts) : 0);
}

} // namespace ulsp::analysis::extract
