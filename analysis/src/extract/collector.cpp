#include "collector.hpp"

#include "bindings.hpp"
#include "collector_nodes.hpp"
#include "csharp_records.hpp"
#include "def_attributes.hpp"
#include "interner.hpp"
#include "keyword_owner.hpp"

#include <algorithm>
#include <string>
#include <tuple>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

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
    : source_(source), scratch_(scratch), defs_(scratch), refs_(scratch),
      primitive_bindings_(scratch), params_(scratch), imports_(scratch), tests_(scratch),
      literals_(scratch), skips_(scratch), maybe_local_(scratch), hidden_(scratch),
      file_scopes_(scratch), global_scopes_(scratch) {}

void Collector::add(const parse::CompiledQuery& query, const parse::Match& match,
                    std::span<const Role> roles, const ExtractionRules& rules, bool from_rules) {
    TSNode name{};
    std::uint32_t name_at = 0;
    TSNode name_path{};
    TSNode name_arguments{};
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
    TSNode spec{};
    TSNode spec_prefix{};
    TSNode test{};
    Role def_role;
    Role ref_role;
    Role test_role;
    Span doc;
    RawParam param{};
    for (const auto& c : match.captures) {
        const Role& role = roles[c.id];
        switch (role.kind) {
        case RoleKind::name:
            name = c.node;
            name_at = query.strip_front(match.pattern, c.id, parse::node_text(name, source_));
            break;
        case RoleKind::name_path:
            name_path = c.node;
            break;
        case RoleKind::name_arguments:
            name_arguments = c.node;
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
        case RoleKind::parameter:
            param.name = c.node;
            param.keyword_shape = role.label.empty();
            break;
        case RoleKind::parameter_list:
            param.list = c.node;
            break;
        case RoleKind::package:
            package_ = c.node;
            break;
        case RoleKind::import:
        case RoleKind::import_reexport:
            statement = c.node;
            reexport = reexport || role.kind == RoleKind::import_reexport;
            break;
        case RoleKind::import_source:
            spec = c.node;
            break;
        case RoleKind::import_prefix:
            spec_prefix = c.node;
            break;
        case RoleKind::ref_skip:
            skips_.push_back(span_of(c.node));
            break;
        case RoleKind::ref_local:
            maybe_local_.push_back(c.node);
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
        case RoleKind::global_scope:
            global_scopes_.push_back(span_of(c.node));
            break;
        case RoleKind::import_name:
        case RoleKind::none:
            break;
        }
    }
    if (!ts_node_is_null(param.name) && !zero_width(param.name)) {
        params_.push_back(param);
    }
    // Error recovery inserts zero-width MISSING nodes (`= None` gets a MISSING
    // identifier as its target): an empty name is neither a definition nor a
    // use, and a nameless definition has no key.
    const auto record_property =
        !ts_node_is_null(def) && !ts_node_is_null(name)
            ? record_property_elsewhere(def, name, source_, csharp_records_)
            : csharp::BaseProperty::no;
    if (!ts_node_is_null(def) && !ts_node_is_null(name) && !zero_width(name) &&
        record_property != csharp::BaseProperty::yes) {
        defs_.push_back({def_role.def_kind, def, name, qualifier, qualifier_more, doc, &rules,
                         from_rules, absolute, prefix, targets, def_role.label == ".section",
                         def_role.label == ".member", false, name_at, def_role.label == ".setter",
                         name_arguments, record_property == csharp::BaseProperty::unknown});
    }
    if (!ts_node_is_null(def) && !ts_node_is_null(name_path)) {
        // `namespace a::b::c {` is `namespace a { namespace b { namespace c {`:
        // one definition per segment, on the same node, each nested in the
        // one before (finalize() orders a tie on the node by name position).
        for (const TSNode segment : named_leaves(name_path, scratch_)) {
            if (!zero_width(segment)) {
                defs_.push_back({def_role.def_kind, def, segment, TSNode{}, TSNode{}, doc, &rules,
                                 from_rules, false, false, false, false, false, true});
            }
        }
    }
    if (!ts_node_is_null(ref) && std::string_view(ts_node_type(ref)) == "primitive_type" &&
        ref_role.context == RefContext::type) {
        primitive_bindings_.push_back(ref);
    } else if (!ts_node_is_null(ref) && !zero_width(ts_node_is_null(name) ? ref : name)) {
        refs_.push_back({ref_role.context, ts_node_is_null(name) ? ref : name, qualifier,
                         qualifier_more, ref_role.label == ".unnamed", ref_role.label == ".also"});
    }
    if (!ts_node_is_null(test)) {
        tests_.push_back({test_role.kind == RoleKind::test_suite ? TestKind::suite : TestKind::test,
                          test, name});
    }
    if (!ts_node_is_null(statement)) {
        imports_.push_back({statement, spec, TSNode{}, spec_prefix, reexport, wildcard});
        for (const auto& c : match.captures) {
            if (roles[c.id].kind == RoleKind::import_name) {
                const auto at =
                    query.strip_front(match.pattern, c.id, parse::node_text(c.node, source_));
                imports_.push_back({statement, TSNode{}, c.node, TSNode{}, reexport, false, at});
                refs_.push_back({RefContext::import, c.node, {}, {}});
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

    Rows rows(scratch_);
    keep_defs(rows);
    add_defs(f, intern, rows);
    mark_scopes(file_scopes_, Visibility::file, f.defs);
    mark_scopes(global_scopes_, Visibility::global, f.defs);

    add_parameters(f, params_, intern, source_, scratch_);

    add_refs(f, intern, receivers, rows);
    const auto reference_count = f.refs.size();
    // Max-end tree over definition rows. Searching right first preserves the
    // last containing row even when declaration ranges overlap.
    std::size_t base = 1;
    while (base < f.defs.size()) {
        base *= 2;
    }
    std::pmr::vector<std::uint32_t> ends(base * 2, 0, scratch_);
    for (std::size_t i = 0; i < f.defs.size(); ++i) {
        ends[base + i] = f.defs.range[i].bytes.end;
    }
    for (std::size_t i = base; i-- > 1;) {
        ends[i] = std::max(ends[i * 2], ends[i * 2 + 1]);
    }
    for (const auto node : primitive_bindings_) {
        const auto start = ts_node_start_byte(node);
        const auto end = ts_node_end_byte(node);
        const auto upper = std::ranges::upper_bound(f.defs.range, start, {},
                                                    [](const auto& r) { return r.bytes.begin; });
        const auto limit = static_cast<std::size_t>(upper - f.defs.range.begin());
        const auto find = [&](const auto& self, std::size_t index, std::size_t left,
                              std::size_t right) -> std::uint32_t {
            if (left >= limit || ends[index] < end) {
                return kNone;
            }
            if (right - left == 1) {
                return static_cast<std::uint32_t>(left);
            }
            const auto middle = (left + right) / 2;
            const auto found = self(self, index * 2 + 1, middle, right);
            return found != kNone ? found : self(self, index * 2, left, middle);
        };
        f.refs.context.push_back(RefContext::type);
        f.refs.name.push_back(intern(parse::node_text(node, source_)));
        f.refs.range.push_back(range_of(node));
        f.refs.enclosing.push_back(find(find, 1, 0, base));
        f.refs.receiver.emplace_back();
        f.refs.receiver_is_path.push_back(0);
        f.refs.receiver_type.emplace_back();
        f.refs.receiver_via.push_back(TypeVia::none);
        rows.ref_nodes.push_back(node);
    }
    limit_bindings(f, rows.def_nodes, rows.ref_nodes,
                   bindings_into(f, source_, receivers, rows.member_rows, rows.ref_nodes, intern));
    f.refs.context.resize(reference_count);
    f.refs.name.resize(reference_count);
    f.refs.range.resize(reference_count);
    f.refs.enclosing.resize(reference_count);
    f.refs.receiver.resize(reference_count);
    f.refs.receiver_is_path.resize(reference_count);
    f.refs.receiver_type.resize(reference_count);
    f.refs.receiver_via.resize(reference_count);
    add_imports(f, intern);

    // ---- tests and literals, document order.
    const auto marker = [](const RawTest& t) {
        return std::tuple{span_key(t.node), ts_node_is_null(t.name) ? 0 : span_key(t.name), t.kind};
    };
    std::ranges::sort(tests_, {}, marker);
    // A test matches once per attribute that marks it (`[TestCase(1)] [TestCase(2)]`).
    const auto repeated = std::ranges::unique(tests_, {}, marker);
    tests_.erase(repeated.begin(), repeated.end());
    for (const auto& t : tests_) {
        auto def = kNone;
        if (const auto it = rows.by_node_span.find(span_key(t.node));
            it != rows.by_node_span.end()) {
            def = rows.emitted[it->second];
        } else if (!ts_node_is_null(t.name)) {
            if (const auto n = rows.by_name_span.find(span_key(t.name));
                n != rows.by_name_span.end()) {
                def = rows.emitted[n->second];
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
