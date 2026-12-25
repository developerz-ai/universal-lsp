#include "collector.hpp"

#include "analysis/parse/children.hpp"
#include "bindings.hpp"
#include "collector_nodes.hpp"
#include "cpp_declarators.hpp"
#include "cpp_macro_use.hpp"
#include "csharp_records.hpp"
#include "def_attributes.hpp"
#include "def_extents.hpp"
#include "doc_comments.hpp"
#include "engine/core/one_line.hpp"
#include "interner.hpp"
#include "keyword_owner.hpp"
#include "rust_path_refs.hpp"
#include "rust_tokens.hpp"

#include <algorithm>
#include <set>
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
        if (ts_node_named_child_count(n) == 0) {
            out.push_back(n);
        }
        const auto first = stack.size();
        for (const TSNode child : parse::named_children(n)) {
            stack.push_back(child);
        }
        std::reverse(stack.begin() + static_cast<std::ptrdiff_t>(first), stack.end());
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
    : source_(source), scratch_(scratch), defs_(scratch), refs_(scratch), params_(scratch),
      imports_(scratch), import_parts_(scratch), part_names_(scratch), no_defs_(scratch),
      tests_(scratch), providers_(scratch), not_provided_(scratch), literals_(scratch),
      routes_(source), skips_(scratch), patterns_(scratch), bound_types_(scratch),
      other_self_(scratch), maybe_local_(scratch), hidden_(scratch), hidden_reads_(scratch),
      parameter_reads_(scratch), doc_attributes_(scratch), csharp_records_(scratch),
      file_scopes_(scratch), global_scopes_(scratch) {}

void Collector::add(const parse::CompiledQuery& query, const parse::Match& match,
                    std::span<const Role> roles, const ExtractionRules& rules, bool from_rules) {
    if (quoted_ && of_a_whole_file(match, roles)) {
        return;
    }
    TSNode name{};
    parse::Cut name_cut;
    parse::Cut qualifier_cut;
    TSNode name_path{};
    TSNode name_arguments{};
    TSNode qualifier{};
    TSNode qualifier_more{};
    bool absolute = false;
    bool prefix = false;
    bool targets = false;
    TSNode def{};
    TSNode ref{};
    TSNode maybe_local{};
    TSNode statement{};
    TSNode part{};
    bool reexport = false;
    bool project = false;
    bool wildcard = false;
    TSNode spec{};
    bool extension = false;
    TSNode receiver{};
    TSNode spec_prefix{};
    TSNode test{};
    TSNode title{};
    TSNode last_title{};
    TSNode fixture{};
    TSNode provider{};
    TSNode provided_name{};
    bool everywhere = false;
    Role def_role;
    Role ref_role;
    Role test_role;
    Span doc;
    TSNode attribute{};
    TSNode bound{};
    TSNode bound_type{};
    RawParam param{};
    TSNode elsewhere{};
    TSNode here{};
    for (const auto& c : match.captures) {
        const Role& role = roles[c.id];
        switch (role.kind) {
        case RoleKind::route:
            routes_.add(query, match);
            for (const auto& handler : match.captures) { // `show` may be a parameter
                if (query.capture_name(handler.id) == "route.handler" &&
                    is_bare(handler.node, source_)) {
                    maybe_local_.push_back({handler.node});
                }
            }
            return;
        case RoleKind::name:
            name = c.node;
            name_cut = query.cut(match.pattern, c.id, parse::node_text(name, source_));
            break;
        case RoleKind::name_declarator:
            name = declared_name(c.node);
            break;
        case RoleKind::name_path:
            name_path = c.node;
            break;
        case RoleKind::name_arguments:
            name_arguments = c.node;
            break;
        case RoleKind::qualifier:
            if (ts_node_is_null(qualifier)) {
                qualifier = c.node;
                qualifier_cut = query.cut(match.pattern, c.id, parse::node_text(c.node, source_));
            } else {
                qualifier_more = c.node;
            }
            absolute = absolute || role.label == ".absolute" || role.label == ".targets";
            prefix = prefix || role.label == ".prefix";
            targets = targets || role.label == ".targets";
            break;
        case RoleKind::receiver:
            extension = extension || role.label != ".interface";
            receiver = role.label != ".unnamed" ? c.node : receiver;
            break;
        case RoleKind::doc:
            if (is_comment(c.node)) {
                break; // doc_above finds it, by the same rule for every language
            }
            doc = doc.empty() ? span_of(c.node)
                              : Span{std::min(doc.begin, ts_node_start_byte(c.node)),
                                     std::max(doc.end, ts_node_end_byte(c.node))};
            break;
        case RoleKind::doc_attribute:
            attribute = c.node;
            break;
        case RoleKind::def:
            def = c.node;
            def_role = role;
            break;
        case RoleKind::def_skip:
            no_defs_.insert(c.node.id);
            break;
        case RoleKind::def_until:
            until_ = std::min(until_, ts_node_start_byte(c.node));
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
        case RoleKind::file_class:
            file_class_ = c.node;
            break;
        case RoleKind::name_elsewhere:
            elsewhere = c.node;
            break;
        case RoleKind::name_here:
            here = c.node;
            break;
        case RoleKind::import:
        case RoleKind::import_reexport:
            statement = c.node;
            reexport = reexport || role.kind == RoleKind::import_reexport;
            break;
        case RoleKind::import_part:
            part = c.node;
            break;
        case RoleKind::import_project:
            statement = c.node;
            project = true;
            break;
        case RoleKind::import_source:
            spec = c.node;
            break;
        case RoleKind::import_prefix:
            spec_prefix = c.node;
            break;
        case RoleKind::ref_skip:
            skips_.push_back({span_of(c.node), role.label == ".unowned"});
            break;
        case RoleKind::other_self_scope:
            other_self_.push_back(span_of(c.node));
            break;
        case RoleKind::pattern_scope:
            patterns_.push_back(span_of(c.node));
            break;
        case RoleKind::binding:
            bound = c.node;
            break;
        case RoleKind::binding_type:
            bound_type = c.node;
            break;
        case RoleKind::ref_local:
            maybe_local = c.node;
            break;
        case RoleKind::ref_path:
            rust_path_refs(c.node, source_, [&](RefContext context, TSNode used) {
                refs_.push_back({.context = context, .name = used});
            });
            break;
        case RoleKind::ref_tokens:
            rust_token_refs(c.node, source_, [&](const RustTokenRef& r) {
                refs_.push_back({.context = r.context,
                                 .name = r.name,
                                 .owner = r.owner,
                                 .also = r.also,
                                 .guarded = r.guarded});
                if (r.maybe_local) {
                    maybe_local_.push_back({r.name});
                }
            });
            break;
        case RoleKind::test:
        case RoleKind::test_suite:
        case RoleKind::test_named:
            test = c.node;
            test_role = role;
            break;
        case RoleKind::test_title:
            title = ts_node_is_null(title) ? c.node : title;
            last_title = c.node;
            break;
        case RoleKind::test_fixture:
            fixture = c.node;
            break;
        case RoleKind::provider:
            (role.label == ".name" ? provided_name : provider) = c.node;
            everywhere = everywhere || role.label == ".everywhere";
            break;
        case RoleKind::ref_not_provided:
            not_provided_.push_back(c.node);
            break;
        case RoleKind::literal:
            literals_.push_back(
                {role.label, c.node,
                 query.strip(match.pattern, c.id, parse::node_text(c.node, source_))});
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
    if (!ts_node_is_null(elsewhere) && !ts_node_is_null(here)) {
        elsewhere_.emplace_back(elsewhere, here);
    }
    if (!ts_node_is_null(attribute)) {
        Span& known = doc_attributes_[span_key(attribute)];
        known = known.empty() ? doc : known; // `@doc` matches as one and as any attribute
    }
    const bool bare_read = !ts_node_is_null(maybe_local) && !ts_node_is_null(ref) &&
                           ref_role.context == RefContext::read;
    if (!ts_node_is_null(maybe_local)) {
        maybe_local_.push_back({maybe_local, bare_read});
    }
    if (!ts_node_is_null(param.name) && !zero_width(param.name)) {
        params_.push_back(param);
    }
    // `int a::B::run() {}`: the grammar of C++ nests a path to the right. Its last name is
    // the definition's, and all before it the qualifier.
    std::uint32_t qualifier_end = 0;
    while (!ts_node_is_null(def) && !ts_node_is_null(qualifier) &&
           type_of(name) == "qualified_identifier") {
        const TSNode scope = field_of(name, Field::scope);
        qualifier_end = ts_node_is_null(scope) ? qualifier_end : ts_node_end_byte(scope);
        name = field_of(name, Field::name);
    }
    // Error recovery inserts zero-width MISSING nodes (`= None` gets a MISSING
    // identifier as its target): an empty name is neither a definition nor a
    // use, and a nameless definition has no key.
    if (!ts_node_is_null(def) && !ts_node_is_null(name) && !zero_width(name)) {
        def = function_of(def);
        if (const auto parameter = csharp_records_.classify(def, name, source_);
            parameter != RecordParameter::elsewhere) {
            defs_.push_back({def_role.def_kind, def, name, qualifier, qualifier_more, doc, &rules,
                             from_rules, absolute, prefix, targets, def_role.label == ".section",
                             def_role.label == ".member", false, name_cut,
                             def_role.label == ".setter", name_arguments, qualifier_cut});
            defs_.back().handed = parameter == RecordParameter::handed;
            defs_.back().positional = parameter != RecordParameter::none;
            defs_.back().until = def_role.label == ".until";
            defs_.back().on_class = def_role.label == ".static";
            defs_.back().heading = def_role.label == ".title";
            defs_.back().extension = extension;
            defs_.back().receiver = receiver;
            defs_.back().qualifier_end = qualifier_end;
        }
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
    if (!ts_node_is_null(ref) && !zero_width(ts_node_is_null(name) ? ref : name)) {
        const bool key = ref_role.label == ".key";
        refs_.push_back(
            {ref_role.context, ts_node_is_null(name) ? ref : name, qualifier, qualifier_more,
             ref_role.label == ".unnamed", ref_role.label.starts_with(".singleton"),
             ref_role.label == ".also" || key, ref_role.label.ends_with(".guarded"), bare_read,
             ref_role.label == ".provided", ref_role.label == ".many" ? &rules.singular : nullptr,
             name_cut, query.property(match.pattern, "reference.receiver").value_or("")});
        refs_.back().key = key;
    }
    if (!ts_node_is_null(provider)) {
        providers_.push_back({provider, provided_name, everywhere});
    }
    if (!ts_node_is_null(bound) && !ts_node_is_null(bound_type)) {
        bound_types_.emplace(ts_node_start_byte(bound), bound_type);
    }
    if (!ts_node_is_null(test)) {
        const auto kind = test_role.kind == RoleKind::test_suite   ? TestKind::suite
                          : test_role.kind == RoleKind::test_named ? TestKind::named
                                                                   : TestKind::test;
        const bool titled = !ts_node_is_null(last_title);
        tests_.push_back({kind, test, titled ? last_title : name, &rules, title, fixture, titled});
    }
    if (!ts_node_is_null(part) && !ts_node_is_null(statement)) {
        import_parts_.insert_or_assign(part.id, statement);
    } else if (!ts_node_is_null(part)) {
        for (const auto& c : match.captures) {
            if (roles[c.id].kind == RoleKind::import_name) {
                part_names_.push_back(
                    {part.id, c.node,
                     query.cut(match.pattern, c.id, parse::node_text(c.node, source_))});
            }
        }
    }
    if (!ts_node_is_null(statement)) {
        imports_.push_back(
            {statement, spec, TSNode{}, spec_prefix, reexport, wildcard, {}, project});
        for (const auto& c : match.captures) {
            if (roles[c.id].kind == RoleKind::import_name) {
                const auto cut = query.cut(match.pattern, c.id, parse::node_text(c.node, source_));
                imports_.push_back({statement, TSNode{}, c.node, TSNode{}, reexport, false, cut});
                if (!exports_own(statement)) { // there it is a read, or a name for others
                    refs_.push_back({RefContext::import, c.node, {}, {}});
                }
            }
        }
    }
}

void Collector::join_import_parts() {
    for (const auto& n : part_names_) {
        if (const auto of = import_parts_.find(n.part); of != import_parts_.end()) {
            imports_.push_back({of->second, TSNode{}, n.name, TSNode{}, false, false, n.name_cut});
            refs_.push_back({RefContext::import, n.name, {}, {}});
        }
    }
    part_names_.clear();
    import_parts_.clear();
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

FileFacts Collector::finalize(std::string language, const ReceiverRules& receivers,
                              std::span<const parse::MacroSpan> macros, DefExtents* extents) && {
    FileFacts f;
    f.language = std::move(language);
    add_snippets(f);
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

    keep_attributes();
    Rows rows(scratch_);
    rows.macros = macros;
    find_routes();
    f.partial = routes_partial_; // a bound cut the file's routes
    if (f.language == "cpp") {
        std::erase_if(defs_, [&](const RawDef& d) { // facts.scm has the macro's use
            return callable(d.kind) && (cpp_macro_use(d.name, source_) || cpp_befriended(d.name));
        });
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

    type_parameters_.index();
    add_refs(f, intern, receivers, rows);
    if (f.language == "ruby") {
        name_described(f, described());
    }
    limit_bindings(f, rows.def_nodes, rows.ref_nodes,
                   bindings_into(f, source_, receivers, rows.member_rows, rows.ref_nodes,
                                 rows.receivers_at, intern));
    own_attributes(f, intern, rows);
    drop_local_writes(f, rows);
    add_imports(f, intern);

    add_tests(f, intern, rows);
    std::ranges::sort(literals_, {}, [](const RawLiteral& l) { return span_key(l.node); });
    for (const auto& l : literals_) {
        f.literals.label.push_back(intern(l.label));
        f.literals.value.push_back(intern(unquote(l.text)));
        f.literals.range.push_back(range_of(l.node));
    }
    return f;
}

} // namespace ulsp::analysis::extract::detail
