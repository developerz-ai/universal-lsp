#include "analysis/extract/file_facts.hpp"

#include "analysis/parse/injections.hpp"
#include "analysis/parse/locals.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/types/annotate.hpp"
#include "collector.hpp"
#include "cpp_namespace_types.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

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
    for (const auto* q : {&queries.tags(), queries.facts()}) {
        if (q == nullptr || status.cancelled) {
            continue;
        }
        const auto roles = detail::roles_for(*q, context.scratch);
        status.fold(parse::run_query(*q, root, source, options, [&](const parse::Match& m) {
            if (language.id() == "cpp") {
                for (const auto& capture : m.captures) {
                    if (detail::cpp_node_is(capture.node, "using_declaration")) {
                        for (std::uint32_t i = 0; i < ts_node_child_count(capture.node); ++i) {
                            if (detail::cpp_node_is(ts_node_child(capture.node, i), "enum")) {
                                return;
                            }
                        }
                    }
                }
            }
            out.add(m, roles, rules, q != &queries.tags());
        }));
    }
}

// Namespace aliases are not captured by the facts query: the grammar's
// `_namespace_identifier` is hidden from tree-sitter queries. Read them from
// the syntax tree instead, with the same scope/statement spans as directives.
bool cpp_namespace_alias_sites(FileFacts& facts, TSNode root, std::string_view source,
                               const std::stop_token& stop) {
    TSTreeCursor cursor = ts_tree_cursor_new(root);
    bool complete = true;
    for (;;) {
        if (stop.stop_requested()) {
            complete = false;
            break;
        }
        const TSNode node = ts_tree_cursor_current_node(&cursor);
        if (ts_node_type(node) == std::string_view("namespace_alias_definition")) {
            TSNode parts[2]{};
            int count = 0;
            for (std::uint32_t c = 0; c < ts_node_child_count(node) && count < 2; ++c) {
                const TSNode child = ts_node_child(node, c);
                const auto kind = std::string_view(ts_node_type(child));
                if (kind == "namespace_identifier" || kind == "nested_namespace_specifier") {
                    parts[count++] = child;
                }
            }
            if (count == 2) {
                const auto intern = [&](TSNode n) {
                    const std::uint32_t offset = static_cast<std::uint32_t>(facts.strings.size());
                    const auto text = parse::node_text(n, source);
                    facts.strings.append(text);
                    return StrRef{offset, static_cast<std::uint32_t>(text.size())};
                };
                auto& aliases = facts.namespace_aliases;
                aliases.name.push_back(intern(parts[0]));
                aliases.target.push_back(intern(parts[1]));
                aliases.statement.push_back({ts_node_start_byte(node), ts_node_end_byte(node)});
                aliases.scope.push_back({ts_node_start_byte(ts_node_parent(node)),
                                         ts_node_end_byte(ts_node_parent(node))});
            }
        }
        if (ts_tree_cursor_goto_first_child(&cursor)) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(&cursor)) {
            if (stop.stop_requested()) {
                complete = false;
                break;
            }
            if (!ts_tree_cursor_goto_parent(&cursor)) {
                ts_tree_cursor_delete(&cursor);
                return true;
            }
        }
        if (!complete) {
            break;
        }
    }
    ts_tree_cursor_delete(&cursor);
    return complete;
}

} // namespace

core::Result<FileFacts> extract_from_tree(const parse::Language& language, const TSTree* tree,
                                          std::string_view bytes, const ExtractContext& context) {
    const TSNode root = ts_tree_root_node(tree);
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
    // Also stamps cpp_preproc_sensitive for every C++ file, so included headers
    // carry the flag through the include closure during lookup.
    detail::cpp_namespace_type_sites(facts, root, bytes);
    if (language.id() == "cpp" && !cpp_namespace_alias_sites(facts, root, bytes, context.stop)) {
        return core::fail(cancelled());
    }
    detail::cpp_using_declarations(facts, root, bytes);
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
           v(imports.reexport) + v(namespace_directives.name) + v(namespace_directives.statement) +
           v(namespace_directives.scope) + v(namespace_directives.signature_types) +
           v(namespace_aliases.name) + v(namespace_aliases.target) +
           v(namespace_aliases.statement) + v(namespace_aliases.scope) +
           v(using_declarations.name) + v(using_declarations.statement) +
           v(using_declarations.scope) + v(literals.label) + v(literals.value) + v(literals.range) +
           v(tests.kind) + v(tests.name) + v(tests.range) + v(tests.def) + v(bindings.name) +
           v(bindings.type) + v(bindings.scope);
}

} // namespace ulsp::analysis::extract
