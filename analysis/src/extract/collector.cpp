#include "collector.hpp"

#include "def_attributes.hpp"
#include "keyword_owner.hpp"
#include "lexical_hints.hpp"

#include <algorithm>
#include <functional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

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

bool contains(TSNode outer, TSNode inner) {
    return ts_node_start_byte(outer) <= ts_node_start_byte(inner) &&
           ts_node_end_byte(inner) <= ts_node_end_byte(outer);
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

struct ViewHash {
    using is_transparent = void;

    std::size_t operator()(std::string_view s) const noexcept {
        return std::hash<std::string_view>{}(s);
    }
};

class Interner {
public:
    Interner(std::string& out, std::pmr::memory_resource* scratch) : out_(out), map_(scratch) {}

    StrRef operator()(std::string_view s) {
        if (const auto it = map_.find(s); it != map_.end()) {
            return it->second;
        }
        const StrRef ref{static_cast<std::uint32_t>(out_.size()),
                         static_cast<std::uint32_t>(s.size())};
        out_.append(s);
        map_.emplace(std::pmr::string(s, map_.get_allocator()), ref);
        return ref;
    }

private:
    std::string& out_;
    std::pmr::unordered_map<std::pmr::string, StrRef, ViewHash, std::equal_to<>> map_;
};

bool is_self(std::string_view receiver) {
    return receiver == "self" || receiver == "this" || receiver == "$this" || receiver == "@";
}

bool class_like(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type ||
           kind == DefKind::module;
}

// Lexical type bindings (lexical_hints.hpp) for every reference that has one.
template <class Intern>
void bindings_into(FileFacts& f, std::string_view source, const ReceiverRules& rules,
                   Intern& intern) {
    const ConstructionSyntax construction{.type_call = rules.type_call,
                                          .literal = rules.literal,
                                          .any_case_literal = rules.any_case_literal,
                                          .new_method = rules.new_method};
    auto add = [&](std::string_view name, std::string_view type, std::uint32_t scope) {
        // Inside a field or variable definition the binding IS that member:
        // it is visible where the member is, one level up.
        if (scope != kNone &&
            (f.defs.kind[scope] == DefKind::field || f.defs.kind[scope] == DefKind::variable ||
             f.defs.kind[scope] == DefKind::constant)) {
            scope = f.defs.parent[scope];
        }
        if (!name.empty() && name != "_" && !type.empty() && name != type) {
            // Either view may point into f.strings, which interning the
            // other can reallocate: intern from copies.
            const std::string n(name);
            const std::string t(type);
            f.bindings.name.push_back(intern(n));
            f.bindings.type.push_back(intern(t));
            f.bindings.scope.push_back(scope);
        }
    };
    for (std::size_t i = 0; i < f.refs.size(); ++i) {
        const auto& range = f.refs.range[i].bytes;
        const auto receiver = f.str(f.refs.receiver[i]);
        auto scope = f.refs.enclosing[i];
        switch (f.refs.context[i]) {
        case RefContext::write: {
            if (!receiver.empty() && !is_self(receiver)) {
                break;
            }
            if (is_self(receiver)) {
                while (scope != kNone && !class_like(f.defs.kind[scope])) {
                    scope = f.defs.parent[scope];
                }
            }
            const auto name = f.str(f.refs.name[i]);
            auto type = constructed_type_after(source, range.end, construction);
            if (type.empty()) {
                // `self.repo = repo`: the type of a parameter bound just before.
                const auto from = assigned_ident_after(source, range.end);
                for (std::size_t b = f.bindings.size(); b-- > 0 && !from.empty();) {
                    if (f.str(f.bindings.name[b]) == from) {
                        type = f.str(f.bindings.type[b]);
                        break;
                    }
                }
            }
            add(name, type, scope);
            break;
        }
        case RefContext::call:
        case RefContext::instantiate: {
            // `x = new Foo(`, `x = Foo::new(`: the construction starts at the
            // receiver when there is one.
            auto start = range.begin;
            if (!receiver.empty() && receiver != "?") {
                const auto at = source.rfind(receiver, range.begin);
                start = at == std::string_view::npos ? start : static_cast<std::uint32_t>(at);
            }
            // The callee's name is not the type: the initializer has to be
            // constructor-shaped, read by the same seam as a write's.
            const auto lhs = assigned_name_before(source, start);
            if (!lhs.empty()) {
                const auto end = static_cast<std::uint32_t>(lhs.data() - source.data()) +
                                 static_cast<std::uint32_t>(lhs.size());
                add(lhs, constructed_type_after(source, end, construction), scope);
            }
            break;
        }
        case RefContext::type: {
            const std::string type(f.str(f.refs.name[i])); // outlives add()s that grow f.strings
            if (receiver.empty()) {
                add(annotated_name_before(source, range.begin), type, scope);
            }
            if (rules.declarations == DeclarationOrder::type_name) {
                add(declared_name_after(source, range.end), type, scope);
            } else if (rules.declarations == DeclarationOrder::name_type) {
                add(go_declared_name_before(source, range.begin), type, scope);
            }
            break;
        }
        case RefContext::read:
        case RefContext::import:
        case RefContext::inherit:
        case RefContext::decorate:
            break;
        }
    }
}

} // namespace

Collector::Collector(std::string_view source, std::pmr::memory_resource* scratch)
    : source_(source), scratch_(scratch), defs_(scratch), refs_(scratch), imports_(scratch),
      tests_(scratch), literals_(scratch), file_scopes_(scratch) {}

void Collector::add(const parse::Match& match, std::span<const Role> roles,
                    const ExtractionRules& rules, bool from_rules) {
    TSNode name{};
    TSNode name_path{};
    TSNode qualifier{};
    TSNode def{};
    TSNode ref{};
    TSNode statement{};
    bool reexport = false;
    TSNode spec{};
    TSNode test{};
    Role def_role;
    Role ref_role;
    Role test_role;
    Span doc;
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
            qualifier = c.node;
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
        case RoleKind::import:
            statement = c.node;
            break;
        case RoleKind::import_reexport:
            statement = c.node;
            reexport = true;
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
        case RoleKind::file_scope:
            file_scopes_.push_back(span_of(c.node));
            break;
        case RoleKind::import_name:
        case RoleKind::none:
            break;
        }
    }
    // Error recovery inserts zero-width MISSING nodes (`= None` gets a MISSING
    // identifier as its target): an empty name is neither a definition nor a
    // use, and a nameless definition has no key.
    if (!ts_node_is_null(def) && !ts_node_is_null(name) && !zero_width(name)) {
        defs_.push_back({def_role.def_kind, def, name, qualifier, doc, &rules, from_rules});
    }
    if (!ts_node_is_null(def) && !ts_node_is_null(name_path)) {
        // `namespace a::b::c {` is `namespace a { namespace b { namespace c {`:
        // one definition per segment, on the same node, each nested in the
        // one before (finalize() orders a tie on the node by name position).
        for (const TSNode segment : named_leaves(name_path, scratch_)) {
            if (!zero_width(segment)) {
                defs_.push_back(
                    {def_role.def_kind, def, segment, TSNode{}, doc, &rules, from_rules});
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
        imports_.push_back({statement, spec, TSNode{}, reexport});
        for (const auto& c : match.captures) {
            if (roles[c.id].kind == RoleKind::import_name) {
                imports_.push_back({statement, TSNode{}, c.node, reexport});
                refs_.push_back({RefContext::import, c.node});
            }
        }
    }
}

FileFacts Collector::finalize(std::string language, const ReceiverRules& receivers) && {
    FileFacts f;
    f.language = std::move(language);
    Interner intern(f.strings, scratch_);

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
            if (k.doc.empty()) {
                k.doc = d.doc;
            }
            if (ts_node_is_null(k.qualifier)) {
                k.qualifier = d.qualifier;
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
    std::pmr::unordered_map<std::uint64_t, std::uint32_t> ordinals(scratch_);
    for (std::uint32_t i = 0; i < kept.size(); ++i) {
        const RawDef& d = *kept[i];
        while (!stack.empty() && !contains(kept[stack.back()]->node, d.node)) {
            stack.pop_back();
        }
        const auto parent = stack.empty() ? kNone : stack.back();
        stack.push_back(i);

        const auto name_text = parse::node_text(d.name, source_);
        const StrRef name = intern(name_text);
        StrRef qualified = name;
        if (parent != kNone || !ts_node_is_null(d.qualifier)) {
            // parent.qualified [⟂ explicit qualifier: receiver, impl type, Foo:: scope] ⟂ name
            std::string q(parent != kNone ? f.str(defs.qualified_name[parent])
                                          : std::string_view{});
            if (!ts_node_is_null(d.qualifier)) {
                if (!q.empty()) {
                    q += d.rules->qualifier;
                }
                q += parse::node_text(d.qualifier, source_);
            }
            q += d.rules->qualifier;
            q += name_text;
            qualified = intern(q);
        }
        const auto key =
            (std::uint64_t{qualified.offset} << 8U) | static_cast<std::uint8_t>(d.kind);
        const auto head = head_attributes(d.node, d.name, source_, *d.rules);

        if (python && d.kind == DefKind::variable && parent != kNone &&
            is_keyword_parameter(d.name, positional_cutoffs)) {
            defs.keyword_parameters.push_back(static_cast<std::uint32_t>(defs.size()));
        }
        defs.kind.push_back(d.kind);
        defs.name.push_back(name);
        defs.qualified_name.push_back(qualified);
        defs.range.push_back(range_of(d.node));
        defs.name_range.push_back(range_of(d.name));
        defs.signature.push_back(signature_span(d.node, d.name, source_));
        defs.doc.push_back(d.doc);
        defs.visibility.push_back(head.visibility);
        defs.modifiers.push_back(head.modifiers);
        defs.parent.push_back(parent);
        defs.ordinal.push_back(ordinals[key]++);
        defs.type.emplace_back(); // Tier 3 fills it (types/annotate)
    }
    mark_file_scopes(file_scopes_, defs);

    // ---- references: one per name span, most specific context; never a def's own name.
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
        while (!stack.empty() && !contains(kept[stack.back()]->node, r.name)) {
            stack.pop_back();
        }
        f.refs.context.push_back(r.context);
        f.refs.name.push_back(intern(parse::node_text(r.name, source_)));
        f.refs.range.push_back(range_of(r.name));
        f.refs.enclosing.push_back(stack.empty() ? kNone : stack.back());
        if (python && r.context == RefContext::call) {
            call_refs.emplace(key, static_cast<std::uint32_t>(f.refs.size() - 1));
        } else if (python && r.context == RefContext::read) {
            record_keyword_owner(f.refs, r.name, call_refs);
        }
        const auto receiver = receiver_before(source_, at, syntax);
        f.refs.receiver.push_back(intern(receiver.text));
        f.refs.receiver_is_path.push_back(receiver.path ? 1 : 0);
        f.refs.receiver_type.emplace_back();
        f.refs.receiver_via.push_back(TypeVia::none);
    }
    bindings_into(f, source_, receivers, intern);

    // ---- imports: pieces grouped by statement.
    std::ranges::stable_sort(imports_, {},
                             [](const RawImportPiece& p) { return span_key(p.statement); });
    for (std::size_t i = 0; i < imports_.size();) {
        const auto key = span_key(imports_[i].statement);
        std::string_view spec;
        bool reexport = false;
        const auto first = static_cast<std::uint32_t>(f.imports.bound_names.size());
        std::pmr::unordered_set<std::uint64_t> seen(scratch_);
        for (; i < imports_.size() && span_key(imports_[i].statement) == key; ++i) {
            const auto& p = imports_[i];
            reexport = reexport || p.reexport;
            if (spec.empty() && !ts_node_is_null(p.source)) {
                spec = unquote(parse::node_text(p.source, source_));
            }
            if (!ts_node_is_null(p.name) && seen.insert(span_key(p.name)).second) {
                f.imports.bound_names.push_back(intern(parse::node_text(p.name, source_)));
            }
        }
        f.imports.spec.push_back(intern(spec));
        f.imports.reexport.push_back(reexport ? 1 : 0);
        f.imports.range.push_back(range_of(imports_[i - 1].statement));
        f.imports.first_bound.push_back(first);
        f.imports.bound_count.push_back(static_cast<std::uint32_t>(f.imports.bound_names.size()) -
                                        first);
    }

    // ---- tests and literals, document order.
    std::ranges::sort(tests_, {}, [](const RawTest& t) { return span_key(t.node); });
    for (const auto& t : tests_) {
        auto def = kNone;
        if (const auto it = by_node_span.find(span_key(t.node)); it != by_node_span.end()) {
            def = it->second;
        } else if (!ts_node_is_null(t.name)) {
            if (const auto n = by_name_span.find(span_key(t.name)); n != by_name_span.end()) {
                def = n->second;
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
