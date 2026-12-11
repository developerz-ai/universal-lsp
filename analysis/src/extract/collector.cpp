#include "collector.hpp"

#include "bindings.hpp"
#include "def_attributes.hpp"
#include "interner.hpp"
#include "java_parameters.hpp"
#include "keyword_owner.hpp"
#include "lexical_hints.hpp"

#include <algorithm>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

std::uint64_t span_key(TSNode node) {
    return (std::uint64_t{ts_node_start_byte(node)} << 32U) | ts_node_end_byte(node);
}

bool zero_width(TSNode node) {
    return ts_node_end_byte(node) <= ts_node_start_byte(node);
}

/// The named leaves under `node`, in document order: the segments of a path.
std::pmr::vector<TSNode> named_leaves(TSNode node, std::pmr::memory_resource* scratch) {
    std::pmr::vector<TSNode> out(scratch);
    std::pmr::vector<TSNode> stack({node}, scratch);
    while (!stack.empty()) {
        const TSNode n = stack.back();
        stack.pop_back();
        const auto count = ts_node_named_child_count(n);
        if (count == 0) {
            out.push_back(n);
        }
        for (auto i = count; i-- > 0;) {
            stack.push_back(ts_node_named_child(n, i));
        }
    }
    return out;
}

Span span_of(TSNode node) {
    return {ts_node_start_byte(node), ts_node_end_byte(node)};
}

Range section_range(TSNode node) {
    auto range = range_of(node);
    const std::string_view type = ts_node_type(node);
    auto sibling = ts_node_next_named_sibling(node);
    while (!ts_node_is_null(sibling) && ts_node_type(sibling) != type) {
        sibling = ts_node_next_named_sibling(sibling);
    }
    if (ts_node_is_null(sibling)) {
        const auto parent = ts_node_parent(node);
        range.bytes.end = ts_node_end_byte(parent);
        const auto point = ts_node_end_point(parent);
        range.end_line = point.row;
        range.end_col = point.column;
    } else {
        range.bytes.end = ts_node_start_byte(sibling);
        const auto point = ts_node_start_point(sibling);
        range.end_line = point.row;
        range.end_col = point.column;
    }
    return range;
}

bool contains(Span outer, TSNode inner) {
    return outer.begin <= ts_node_start_byte(inner) && ts_node_end_byte(inner) <= outer.end;
}

// `reference.class` names a class at a use site; which use is in the node type.
RefContext class_ref_context(TSNode node) {
    const std::string_view type = ts_node_type(node);
    for (const std::string_view word : {"new", "creation", "instantiat"}) {
        if (type.find(word) != std::string_view::npos) {
            return RefContext::instantiate;
        }
    }
    for (const std::string_view word :
         {"super", "heritage", "extends", "implements", "base", "inherit"}) {
        if (type.find(word) != std::string_view::npos) {
            return RefContext::inherit;
        }
    }
    return RefContext::type;
}

} // namespace

Collector::Collector(std::string_view source, std::pmr::memory_resource* scratch)
    : source_(source), scratch_(scratch), defs_(scratch), refs_(scratch), imports_(scratch),
      tests_(scratch), literals_(scratch), file_scopes_(scratch), namespace_aliases_(scratch),
      inline_namespaces_(scratch), using_enums_(scratch), class_scope_using_(scratch),
      block_scope_usings_(scratch) {}

void Collector::add(const parse::Match& match, std::span<const Role> roles,
                    const ExtractionRules& rules, bool from_rules) {
    TSNode name{};
    TSNode name_path{};
    TSNode qualifier{};
    TSNode qualifier_more{};
    bool absolute = false;
    bool prefix = false;
    bool targets = false;
    TSNode def{};
    TSNode ref{};
    TSNode statement{};
    bool reexport = false;
    bool wildcard = false;
    bool namespace_directive = false;
    TSNode spec{};
    TSNode test{};
    Role def_role;
    Role ref_role;
    Role test_role;
    Span doc;

    // C++ namespace construct temporary state
    TSNode alias_name{};
    TSNode alias_target{};
    TSNode inline_ns_name{};
    TSNode inline_ns_inline_keyword{};
    TSNode using_enum_target{};
    TSNode class_using_target{};
    TSNode using_namespace_target{};
    TSNode using_decl_target{};
    TSNode block_using_scope{};
    TSNode block_using_namespace{};
    TSNode block_using_target{};
    bool block_using_is_decl = false;

    for (const auto& c : match.captures) {
        const Role& role = roles[c.id];
        switch (role.kind) {
        case RoleKind::name:
            name = c.node;
            break;
        case RoleKind::name_path:
            name_path = c.node;
            break;
        case RoleKind::qualifier:
            (ts_node_is_null(qualifier) ? qualifier : qualifier_more) = c.node;
            absolute = absolute || role.label == ".absolute" || role.label == ".targets";
            prefix = prefix || role.label == ".prefix";
            targets = targets || role.label == ".targets";
            break;
        case RoleKind::doc:
            doc = doc.empty() ? span_of(c.node)
                              : Span{std::min(doc.begin, ts_node_start_byte(c.node)),
                                     std::max(doc.end, ts_node_end_byte(c.node))};
            break;
        case RoleKind::def:
            def = c.node;
            def_role = role;
            break;
        case RoleKind::ref:
        case RoleKind::ref_class:
        case RoleKind::ref_parameter_read:
            ref = role.kind == RoleKind::ref_parameter_read ? direct_parameter_read(c.node, source_)
                                                            : c.node;
            ref_role = role;
            if (role.kind == RoleKind::ref_class) {
                ref_role.context = class_ref_context(c.node);
            }
            break;
        case RoleKind::package:
            package_ = c.node;
            break;
        case RoleKind::import:
        case RoleKind::import_reexport:
        case RoleKind::import_namespace:
            statement = c.node;
            reexport = reexport || role.kind == RoleKind::import_reexport;
            namespace_directive = namespace_directive || role.kind == RoleKind::import_namespace;
            break;
        case RoleKind::import_source:
            spec = c.node;
            break;
        case RoleKind::test:
        case RoleKind::test_suite:
            test = c.node;
            test_role = role;
            break;
        case RoleKind::literal:
            literals_.push_back({role.label, c.node});
            break;
        case RoleKind::import_wildcard:
            wildcard = true;
            break;
        case RoleKind::file_scope:
            file_scopes_.push_back(span_of(c.node));
            break;
        case RoleKind::namespace_alias_name:
            alias_name = c.node;
            break;
        case RoleKind::namespace_alias_target:
            alias_target = c.node;
            break;
        case RoleKind::inline_namespace_name:
            inline_ns_name = c.node;
            break;
        case RoleKind::inline_namespace_inline_keyword:
            inline_ns_inline_keyword = c.node;
            break;
        case RoleKind::using_enum_target:
            using_enum_target = c.node;
            break;
        case RoleKind::class_using_target:
            class_using_target = c.node;
            break;
        case RoleKind::using_directive_namespace:
            namespace_directive = true;
            using_namespace_target = c.node;
            break;
        case RoleKind::namespace_using_declaration:
            using_decl_target = c.node;
            break;
        case RoleKind::block_using_namespace:
            block_using_namespace = c.node;
            break;
        case RoleKind::block_using_target:
            block_using_target = c.node;
            break;
        case RoleKind::import_name:
        case RoleKind::none:
            break;
        }
    }

    // Store namespace alias
    if (!ts_node_is_null(alias_name) && !ts_node_is_null(alias_target)) {
        namespace_aliases_.push_back({alias_name, alias_target, statement});
    }
    // Store inline namespace
    if (!ts_node_is_null(inline_ns_name) && !ts_node_is_null(inline_ns_inline_keyword)) {
        inline_namespaces_.push_back({inline_ns_name, inline_ns_inline_keyword, statement});
    }
    // Store using enum
    if (!ts_node_is_null(using_enum_target)) {
        using_enums_.push_back({using_enum_target, statement, TSNode{}});
    }
    // Store class-scope using declaration
    if (!ts_node_is_null(class_using_target)) {
        class_scope_using_.push_back({class_using_target, statement, TSNode{}});
    }
    // Store block-scope using
    if (!ts_node_is_null(block_using_scope) && !ts_node_is_null(block_using_namespace)) {
        block_scope_usings_.push_back(
            {block_using_scope, block_using_namespace, statement, block_using_is_decl});
    }

    // Error recovery inserts zero-width MISSING nodes (`= None` gets a MISSING
    // identifier as its target): an empty name is neither a definition nor a
    // use, and a nameless definition has no key.
    if (!ts_node_is_null(def) && !ts_node_is_null(name) && !zero_width(name)) {
        defs_.push_back({def_role.def_kind, def, name, qualifier, qualifier_more, doc, &rules,
                         from_rules, absolute, prefix, targets, def_role.label == ".section"});
    }
    if (!ts_node_is_null(def) && !ts_node_is_null(name_path)) {
        // `namespace a::b::c {` is `namespace a { namespace b { namespace c {`:
        // one definition per segment, on the same node, each nested in the
        // one before (finalize() orders a tie on the node by name position).
        for (const TSNode segment : named_leaves(name_path, scratch_)) {
            if (!zero_width(segment)) {
                defs_.push_back({def_role.def_kind, def, segment, TSNode{}, TSNode{}, doc, &rules,
                                 from_rules, false, false, false, false});
            }
        }
    }
    if (!ts_node_is_null(ref) && !zero_width(ts_node_is_null(name) ? ref : name)) {
        refs_.push_back({ref_role.context, ts_node_is_null(name) ? ref : name});
    }
    if (!ts_node_is_null(test)) {
        tests_.push_back({test_role.kind == RoleKind::test_suite ? TestKind::suite : TestKind::test,
                          test, name});
    }
    if (!ts_node_is_null(statement)) {
        RawImportPiece p{statement,
                         spec,
                         TSNode{},
                         reexport,
                         wildcard,
                         namespace_directive,
                         using_namespace_target,
                         using_decl_target};
        imports_.push_back(p);
        for (const auto& c : match.captures) {
            if (roles[c.id].kind == RoleKind::import_name) {
                RawImportPiece p2{statement, TSNode{}, c.node,   reexport,
                                  false,     false,    TSNode{}, TSNode{}};
                imports_.push_back(p2);
                refs_.push_back({RefContext::import, c.node});
            }
        }
    }
}

FileFacts Collector::finalize(std::string language, const ReceiverRules& receivers) && {
    FileFacts f;
    f.language = std::move(language);
    Interner intern(f.strings, scratch_);
    if (!ts_node_is_null(package_)) {
        for (const auto part : named_leaves(package_, scratch_)) {
            if (ts_node_is_extra(part) || zero_width(part)) {
                continue;
            }
            if (!f.package.empty()) {
                f.package += '.';
            }
            f.package += parse::node_text(part, source_);
        }
    }

    // ---- definitions: document order, outermost first; one per name span.
    // Stable: on a tie (same node from tags.scm and the facts query) the
    // tags.scm match, added first, keeps its kind.
    std::ranges::stable_sort(defs_, [](const RawDef& a, const RawDef& b) {
        return std::make_tuple(ts_node_start_byte(a.node), ~ts_node_end_byte(a.node),
                               ts_node_start_byte(a.name)) <
               std::make_tuple(ts_node_start_byte(b.node), ~ts_node_end_byte(b.node),
                               ts_node_start_byte(b.name));
    });
    std::pmr::unordered_map<std::uint64_t, std::uint32_t> by_name_span(scratch_);
    std::pmr::unordered_map<std::uint64_t, std::uint32_t> by_node_span(scratch_);
    std::pmr::vector<RawDef*> kept(scratch_);
    for (auto& d : defs_) {
        const auto [it, inserted] =
            by_name_span.try_emplace(span_key(d.name), static_cast<std::uint32_t>(kept.size()));
        if (inserted) {
            kept.push_back(&d);
            by_node_span.try_emplace(span_key(d.node), it->second);
        } else {
            // A second match on the same name contributes what the first lacked.
            RawDef& k = *kept[it->second];
            k.section = k.section || d.section;
            if (k.doc.empty()) {
                k.doc = d.doc;
            }
            if (ts_node_is_null(k.qualifier)) {
                k.qualifier = d.qualifier;
                k.qualifier_more = d.qualifier_more;
                k.absolute = d.absolute;
                k.prefix = d.prefix;
                k.targets = d.targets;
            }
            if (d.from_rules && !k.from_rules) {
                k.kind = d.kind; // the language's rules know better than generic tags.scm
                k.from_rules = true;
            }
        }
    }

    auto& defs = f.defs;
    const bool python = f.language == "python";
    std::pmr::unordered_map<std::uint32_t, std::uint32_t> positional_cutoffs(scratch_);
    std::pmr::vector<std::uint32_t> stack(scratch_);
    // A declaration may emit several symbols sharing one body. Keep their
    // contiguous rows for reference ownership and use the first for lexical nesting.
    std::pmr::vector<std::uint32_t> emitted(scratch_);
    std::pmr::vector<std::uint32_t> emitted_count(scratch_);
    std::pmr::vector<Range> ranges(scratch_);
    std::pmr::unordered_map<std::uint64_t, std::uint32_t> ordinals(scratch_);
    for (std::uint32_t i = 0; i < kept.size(); ++i) {
        const RawDef& d = *kept[i];
        ranges.push_back(d.section ? section_range(d.node) : range_of(d.node));
        while (!stack.empty() && !contains(ranges[stack.back()].bytes, d.node)) {
            stack.pop_back();
        }
        const auto parent = stack.empty() ? kNone : emitted[stack.back()];
        stack.push_back(i);

        const auto name_text = parse::node_text(d.name, source_);
        const StrRef name = intern(name_text);
        std::string q(parent != kNone && !d.absolute ? f.str(defs.qualified_name[parent])
                                                     : std::string_view{});
        if (d.prefix) {
            std::string outer(parse::node_text(d.qualifier, source_));
            if (!q.empty()) {
                outer += d.rules->qualifier;
                outer += q;
            }
            q = std::move(outer);
        } else if (!ts_node_is_null(d.qualifier)) {
            if (!q.empty()) {
                q += d.rules->qualifier;
            }
            q += parse::node_text(d.qualifier, source_);
        }
        const auto head = head_attributes(d.node, d.name, source_, *d.rules);
        const auto emit = [&](TSNode extra) {
            auto qualified = name;
            if (!q.empty()) {
                std::string full = q;
                if (!ts_node_is_null(extra)) {
                    full += d.rules->qualifier;
                    full += parse::node_text(extra, source_);
                }
                full += d.rules->qualifier;
                full += name_text;
                qualified = intern(full);
            }
            const auto key =
                (std::uint64_t{qualified.offset} << 8U) | static_cast<std::uint8_t>(d.kind);
            if (python && d.kind == DefKind::variable && parent != kNone &&
                is_keyword_parameter(d.name, positional_cutoffs)) {
                defs.keyword_parameters.push_back(static_cast<std::uint32_t>(defs.size()));
            }
            defs.kind.push_back(d.kind);
            defs.name.push_back(name);
            defs.qualified_name.push_back(qualified);
            defs.range.push_back(ranges[i]);
            defs.name_range.push_back(range_of(d.name));
            defs.signature.push_back(signature_span(d.node, d.name, source_));
            defs.doc.push_back(d.doc);
            defs.visibility.push_back(head.visibility);
            defs.modifiers.push_back(head.modifiers);
            defs.parent.push_back(parent);
            defs.ordinal.push_back(ordinals[key]++);
            defs.type.emplace_back(); // Tier 3 fills it (types/annotate)
            if (f.language == "java") {
                defs.static_parameters.push_back(
                    d.kind == DefKind::method && (head.modifiers & modifier::static_) != 0
                        ? intern(java_static_parameters(d.node, source_))
                        : StrRef{});
            }
        };
        const auto first = static_cast<std::uint32_t>(defs.size());
        if (d.targets) {
            for (std::uint32_t child = 0; child < ts_node_named_child_count(d.qualifier_more);
                 ++child) {
                const auto target = ts_node_named_child(d.qualifier_more, child);
                if (!ts_node_is_extra(target) && !zero_width(target)) {
                    emit(target);
                }
            }
        } else {
            emit(d.qualifier_more);
        }
        emitted_count.push_back(std::max(1U, static_cast<std::uint32_t>(defs.size()) - first));
        emitted.push_back(first == defs.size() ? parent : first);
    }
    mark_file_scopes(file_scopes_, defs);

    // ---- references: one per name span and owner, most specific context.
    std::ranges::sort(refs_, [](const RawRef& a, const RawRef& b) {
        return std::make_tuple(ts_node_start_byte(a.name), ts_node_end_byte(a.name),
                               -ref_context_rank(a.context)) <
               std::make_tuple(ts_node_start_byte(b.name), ts_node_end_byte(b.name),
                               -ref_context_rank(b.context));
    });
    stack.clear();
    const MemberSyntax syntax{.arrow = receivers.arrow, .colon = receivers.colon};
    std::uint32_t next_def = 0;
    std::uint64_t previous = ~std::uint64_t{0};
    std::pmr::unordered_map<std::uint64_t, std::uint32_t> call_refs(scratch_);
    for (const auto& r : refs_) {
        const auto key = span_key(r.name);
        if (key == previous || by_name_span.contains(key)) {
            continue;
        }
        previous = key;
        const auto at = ts_node_start_byte(r.name);
        while (next_def < kept.size() && ts_node_start_byte(kept[next_def]->node) <= at) {
            stack.push_back(next_def++);
        }
        while (!stack.empty() && !contains(ranges[stack.back()].bytes, r.name)) {
            stack.pop_back();
        }
        const auto name = intern(parse::node_text(r.name, source_));
        const auto range = range_of(r.name);
        const auto receiver = receiver_before(source_, at, syntax);
        const auto receiver_name = intern(receiver.text);
        const auto owner = stack.empty() ? kNone : emitted[stack.back()];
        const auto count = stack.empty() ? 1U : emitted_count[stack.back()];
        for (std::uint32_t i = 0; i < count; ++i) {
            f.refs.context.push_back(r.context);
            f.refs.name.push_back(name);
            f.refs.range.push_back(range);
            f.refs.enclosing.push_back(owner + i);
            if (python && r.context == RefContext::call) {
                call_refs.emplace(key, static_cast<std::uint32_t>(f.refs.size() - 1));
            } else if (python && r.context == RefContext::read) {
                record_keyword_owner(f.refs, r.name, call_refs);
            }
            f.refs.receiver.push_back(receiver_name);
            f.refs.receiver_is_path.push_back(receiver.path ? 1 : 0);
            f.refs.receiver_type.emplace_back();
            f.refs.receiver_via.push_back(TypeVia::none);
        }
    }
    bindings_into(f, source_, receivers, intern);
    std::ranges::stable_sort(imports_, {},
                             [](const RawImportPiece& p) { return span_key(p.statement); });
    for (std::size_t i = 0; i < imports_.size();) {
        const auto key = span_key(imports_[i].statement);
        std::string spec;
        bool reexport = false;
        bool wildcard = false;
        bool namespace_directive = false;
        const auto first = static_cast<std::uint32_t>(f.imports.bound_names.size());
        std::pmr::unordered_set<std::uint64_t> seen(scratch_);
        for (; i < imports_.size() && span_key(imports_[i].statement) == key; ++i) {
            const auto& p = imports_[i];
            reexport = reexport || p.reexport;
            wildcard = wildcard || p.wildcard;
            namespace_directive = namespace_directive || p.namespace_directive;
            if (spec.empty() && !ts_node_is_null(p.source)) {
                spec = unquote(parse::node_text(p.source, source_));
            }
            if (!ts_node_is_null(p.name) && seen.insert(span_key(p.name)).second) {
                f.imports.bound_names.push_back(intern(parse::node_text(p.name, source_)));
            }
        }
        const auto statement = imports_[i - 1].statement;
        if (namespace_directive) {
            f.imports.bound_names.resize(first);
            auto& directives = f.namespace_directives;
            // For using directives, use the captured using_namespace_target if available
            std::string ns_spec = spec;
            // Find the piece with using_namespace_target
            for (std::size_t k = 0; k < imports_.size(); ++k) {
                if (span_key(imports_[k].statement) == span_key(statement) &&
                    !ts_node_is_null(imports_[k].using_namespace_target)) {
                    ns_spec =
                        unquote(parse::node_text(imports_[k].using_namespace_target, source_));
                    break;
                }
            }
            directives.name.push_back(intern(ns_spec));
            directives.statement.push_back(span_of(statement));
            directives.scope.push_back(span_of(ts_node_parent(statement)));
            continue;
        }
        if (std::string_view(ts_node_type(statement)) == "import_declaration") {
            for (std::uint32_t c = 0; c < ts_node_child_count(statement); ++c) {
                if (std::string_view(ts_node_type(ts_node_child(statement, c))) == "static") {
                    spec.insert(0, "static ");
                    break;
                }
            }
        }
        if (std::string_view(ts_node_type(statement)) == "import_alias") {
            spec.insert(0, "namespace ");
        }
        f.imports.spec.push_back(intern(wildcard ? spec + ".*" : spec));
        f.imports.reexport.push_back(reexport ? 1 : 0);
        f.imports.range.push_back(range_of(statement));
        f.imports.first_bound.push_back(first);
        f.imports.bound_count.push_back(static_cast<std::uint32_t>(f.imports.bound_names.size()) -
                                        first);
    }

    // ---- C++ namespace aliases
    std::ranges::sort(namespace_aliases_, {},
                      [](const RawNamespaceAlias& a) { return span_key(a.statement); });
    for (const auto& a : namespace_aliases_) {
        f.namespace_aliases.alias_name.push_back(intern(parse::node_text(a.alias_name, source_)));
        f.namespace_aliases.target_namespace.push_back(
            intern(parse::node_text(a.target_namespace, source_)));
        f.namespace_aliases.range.push_back(span_of(a.statement));
    }

    // ---- inline namespaces
    std::ranges::sort(inline_namespaces_, {},
                      [](const RawInlineNamespace& a) { return span_key(a.statement); });
    for (const auto& a : inline_namespaces_) {
        f.inline_namespaces.namespace_name.push_back(
            intern(parse::node_text(a.namespace_name, source_)));
        f.inline_namespaces.inline_keyword.push_back(
            intern(parse::node_text(a.inline_keyword, source_)));
        f.inline_namespaces.range.push_back(span_of(a.statement));
    }

    // ---- using enums
    std::ranges::sort(using_enums_, {},
                      [](const RawUsingEnum& u) { return span_key(u.statement); });
    for (const auto& u : using_enums_) {
        f.using_enums.enum_name.push_back(intern(parse::node_text(u.enum_name, source_)));
        f.using_enums.range.push_back(span_of(u.statement));
        f.using_enums.scope_def.push_back(kNone);
    }

    // ---- class-scope using declarations
    std::ranges::sort(class_scope_using_, {},
                      [](const RawClassScopeUsingDecl& u) { return span_key(u.statement); });
    for (const auto& u : class_scope_using_) {
        f.class_scope_using.target_name.push_back(intern(parse::node_text(u.target_name, source_)));
        f.class_scope_using.range.push_back(span_of(u.statement));
        f.class_scope_using.scope_def.push_back(kNone);
    }

    // ---- block-scope using
    std::ranges::sort(block_scope_usings_, {},
                      [](const RawBlockScopeUsing& u) { return span_key(u.statement); });
    for (const auto& u : block_scope_usings_) {
        f.block_scope_usings.scope.push_back(span_of(u.scope));
        f.block_scope_usings.name_space.push_back(intern(parse::node_text(u.name_space, source_)));
        f.block_scope_usings.statement.push_back(span_of(u.statement));
        f.block_scope_usings.is_declaration.push_back(u.is_declaration ? 1 : 0);
    }

    // After all references are collected and namespace directives populated,
    // populate signature_types for namespace directives
    // Each namespace directive applies to references in its scope
    if (!f.namespace_directives.name.empty() && !f.refs.enclosing.empty()) {
        for (std::size_t i = 0; i < f.namespace_directives.name.size(); ++i) {
            const auto& dir_scope = f.namespace_directives.scope[i];
            for (std::uint32_t ref = 0; ref < f.refs.enclosing.size(); ++ref) {
                std::uint32_t enclosing = f.refs.enclosing[ref];
                // Check if the reference's enclosing scope is within the directive's scope
                while (enclosing != extract::kNone) {
                    const auto& def_range = f.defs.range[enclosing];
                    if (def_range.bytes.begin >= dir_scope.begin &&
                        def_range.bytes.end <= dir_scope.end) {
                        f.namespace_directives.signature_types.push_back(ref);
                        break;
                    }
                    enclosing = f.defs.parent[enclosing];
                }
            }
        }
        // Sort for binary search
        std::ranges::sort(f.namespace_directives.signature_types);
    }

    // ---- tests and literals, document order.
    std::ranges::sort(tests_, {}, [](const RawTest& t) { return span_key(t.node); });
    for (const auto& t : tests_) {
        auto def = kNone;
        if (const auto it = by_node_span.find(span_key(t.node)); it != by_node_span.end()) {
            def = emitted[it->second];
        } else if (!ts_node_is_null(t.name)) {
            if (const auto n = by_name_span.find(span_key(t.name)); n != by_name_span.end()) {
                def = emitted[n->second];
            }
        }
        f.tests.kind.push_back(t.kind);
        f.tests.name.push_back(ts_node_is_null(t.name)
                                   ? StrRef{}
                                   : intern(unquote(parse::node_text(t.name, source_))));
        f.tests.range.push_back(range_of(t.node));
        f.tests.def.push_back(def);
    }
    std::ranges::sort(literals_, {}, [](const RawLiteral& l) { return span_key(l.node); });
    for (const auto& l : literals_) {
        f.literals.label.push_back(intern(l.label));
        f.literals.value.push_back(intern(unquote(parse::node_text(l.node, source_))));
        f.literals.range.push_back(range_of(l.node));
    }
    return f;
}

} // namespace ulsp::analysis::extract::detail