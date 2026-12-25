#include "lookup.hpp"

#include "closed_sets.hpp"
#include "constructors.hpp"
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "imports.hpp"
#include "inherited_types.hpp"
#include "paths.hpp"
#include "providers.hpp"
#include "python_scopes.hpp"
#include "python_super.hpp"
#include "quoted_programs.hpp"
#include "records.hpp"
#include "ruby_lookup.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

Lookup::Lookup(Workspace& ws, FileId file, const extract::FileFacts& facts, FlatSet<Sid>& consulted,
               std::vector<std::string>& stems)
    : ws_(ws), file_(file), self_(ws.records[file]), facts_(facts), consulted_(consulted),
      stems_(stems) {}

Lookup::~Lookup() = default;

CppLookup& Lookup::cpp() {
    if (cpp_ == nullptr) {
        cpp_ = std::make_unique<CppLookup>(*this);
    }
    return *cpp_;
}

RubyLookup& Lookup::ruby() {
    if (ruby_ == nullptr) {
        ruby_ = std::make_unique<RubyLookup>(*this);
    }
    return *ruby_;
}

PythonSuper& Lookup::python_super() {
    if (python_super_ == nullptr) {
        python_super_ = std::make_unique<PythonSuper>(*this);
    }
    return *python_super_;
}

Sid Lookup::consult(std::string_view text) {
    const auto sid = ws_.strings.intern(text);
    consulted_.insert(sid);
    return sid;
}

bool Lookup::visible_from(std::uint32_t scope, std::uint32_t enclosing) const {
    if (scope == extract::kNone) {
        return true;
    }
    for (auto p = enclosing; p != extract::kNone; p = facts_.defs.parent[p]) {
        if (p == scope) {
            return true;
        }
    }
    return false;
}

Outcome Lookup::resolve(std::uint32_t ref) {
    const auto& arity = facts_.cpp->arity;
    const auto call = std::ranges::lower_bound(arity.call, ref);
    passed_.reset();
    if (call != arity.call.end() && *call == ref) {
        passed_ = arity.passed[static_cast<std::size_t>(call - arity.call.begin())];
    }
    QuotedPrograms quoted(*this);
    auto o = quoted.closed(ref)         ? quoted.inside(ref)
             : c_family(self_.language) ? cpp_given(ref)
                                        : resolve_reference(ref);
    quoted.hide(ref, o);
    if (o.found() &&
        std::ranges::none_of(o.targets, [&](SymRef t) { return takes_arguments(t); })) {
        o.demote(); // some overload this lookup did not see
    }
    if (self_.language == "cpp" && facts_.refs.context[ref] == RefContext::type) {
        // A namespace is no use. `json::value v;` beside a variable `json` does not mean that.
        const bool head =
            facts_.refs.receiver_is_path[ref] != 0 && facts_.refs.receiver[ref].length == 0;
        const auto other = [&](SymRef t) {
            const auto kind = rec(t.file).surface().defs.kind[t.def];
            return kind == DefKind::module || (head && !extract::names_type(kind));
        };
        if (std::ranges::any_of(o.targets, other)) {
            const bool certain = o.certain();
            std::erase_if(o.targets, other);
            o = o.targets.empty() ? Outcome::park()
                                  : Outcome::of(std::move(o.targets), Provenance::resolved);
            if (!certain) {
                o.demote();
            }
        }
        if (at_ != extract::kNone) {
            o.demote_if([&](SymRef t) { return !cpp_leads(ref, t); });
        }
    }
    if (self_.language == "rust" && (facts_.refs.guarded[ref] != 0 || !rust_handed_on(o))) {
        o.demote(); // a macro decides what becomes of the name
    }
    if (facts_.language == extract::kDocument) { // two documents are not one program
        o.demote_if([&](SymRef t) { return t.file != file_; });
    }
    if (self_.language == "swift") {
        limit_to_seen(o);
    }
    if (self_.language == "kotlin") {
        o.demote_if([&](SymRef e) { return kotlin_unseen_extension(e); });
    }
    return o;
}

Outcome Lookup::resolve_reference(std::uint32_t ref) {
    const auto& refs = facts_.refs;
    const auto context = refs.context[ref];
    if (context == RefContext::import || refs.keyword_owner(ref) != nullptr) {
        return {}; // a keyword label binds through keyword_argument only
    }
    if (context == RefContext::association) {
        return ruby().associated(ref);
    }
    const auto text = facts_.str(refs.name[ref]), receiver = facts_.str(refs.receiver[ref]);
    const auto enclosing = scope_of(facts_, ref);
    at_ = refs.range[ref].bytes.begin;
    const bool c = c_family(self_.language);
    if (self_.language == "ruby") {
        ruby().ask(ref);
    }
    if (c && cpp_unheard(consult(text))) {
        return Outcome::park(); // whatever the scopes and receivers say
    }
    if (self_.language == "cpp" && context == RefContext::type &&
        !cpp_called(consult(text)).other) {
        return Outcome::park(); // `detail` of `detail::f()`: a namespace, which is no use
    }
    if (c && enclosing != extract::kNone && facts_.defs.kind[enclosing] == DefKind::macro) {
        return cpp_macro_body(ref);
    }
    if (c && !receiver.empty()) {
        const CppLookup::Site site{.offset = at_, .enclosing = enclosing};
        if (auto macros = cpp().macros(consult(text), context, site); macros.decided) {
            return Outcome::of(std::move(macros.targets), Provenance::resolved);
        }
        if (self_.language == "c" && refs.receiver_is_path[ref] != 0) {
            return cpp().c_tag(text, site); // `struct node`
        }
    }
    if (extract::runs_constructor(receiver)) {
        return Constructors(*this).call(receiver, enclosing);
    }
    if (receiver == extract::kProvided) {
        return Providers(*this).handed(text, refs.enclosing[ref]);
    }
    if (!receiver.empty()) {
        // `x.level = v` is the call `x.level=(v)`, never the getter.
        const bool setter = self_.calls_setter(facts_, ref);
        const auto called =
            std::string(text) + std::string(setter ? self_.setter_suffix : std::string_view{});
        if (self_.language == "ruby" && receiver == "super") {
            const auto owner = owner_of(enclosing);
            return owner ? ruby().super_call(*owner, text, rec(file_).is_static(enclosing))
                         : Outcome{};
        }
        if (self_.language == "python" && receiver == "super") {
            if (const auto owner = owner_of(enclosing)) {
                if (auto o = python_super().next(*owner, text, context); o.found()) {
                    return o;
                }
            }
        }
        const auto [members, type] = extract::held(facts_.str(refs.receiver_type[ref]));
        const bool told = !written_elsewhere(ws_, file_, members, consulted_);
        auto o = member(receiver, refs.receiver_is_path[ref] != 0, called,
                        setter ? RefContext::call : context, enclosing,
                        {.via = refs.receiver_via[ref], .text = told ? type : extract::kUndecided});
        if (self_.language == "ruby") {
            ruby().class_call(receiver, o);
            ruby().instance_call(o); // `self.f`
        }
        if (self_.language == "python" && receiver == "super") {
            o.demote(); // no order of its classes has it: Python refuses them, or one is not here
        }
        return o;
    }
    if (parameter_bound(text, context, enclosing)) {
        return {};
    }
    if (const auto dot = text.rfind('.'); self_.unseen_names == extract::UnseenNames::es_module &&
                                          context == RefContext::type &&
                                          dot != std::string_view::npos) {
        // `x: api.Store` is one reference, named by its whole path.
        return member(text.substr(0, dot), false, text.substr(dot + 1), context, enclosing, {});
    }
    if (self_.language == "ruby" && context == RefContext::call) {
        if (const auto owner = owner_of(enclosing)) {
            const bool on_class = rec(file_).is_static(enclosing);
            auto o = ruby().self_call(*owner, text, context, on_class);
            if (o.kind == Outcome::Kind::none) {
                o = by_name(text, context, enclosing);
                ruby().instance_call(o);
            }
            return o;
        }
    }
    if (c) {
        return cpp_bare(text, context, enclosing,
                        context == RefContext::call ? ref : extract::kNone);
    }
    return by_name(text, context, enclosing);
}

bool Lookup::same_language(SymRef target) const {
    const auto& there = rec(target.file).surface();
    if (there.snippets.empty() || at_ == extract::kNone) {
        return true;
    }
    const auto here = facts_.language_at(at_);
    const auto its = there.language_at(there.defs.name_range[target.def].bytes.begin);
    // What shares packages is none in a page: it shows one program in Java, then in Kotlin.
    return here == its ||
           (ws_.languages.family(here) == ws_.languages.family(its) &&
            rules_of(ws_, here).receivers.unseen_names != extract::UnseenNames::package);
}

bool Lookup::reachable(const NameEntry& e) {
    if (!e.file_local || e.ref.file == file_) {
        return true;
    }
    const auto& there = rec(e.ref.file);
    // A header's internal-linkage definitions belong to whoever includes it.
    return there.header && e.family == self_.family &&
           cpp().unit().first(e.ref.file, 0).has_value() &&
           cpp().visible(e.ref.file, there.surface().defs.name_range[e.ref.def].bytes.end, at_);
}

bool Lookup::namespace_function(SymRef ref) const {
    const auto& record = rec(ref.file);
    const auto& facts = record.surface();
    if (record.language != "cpp" || !extract::cpp_out_of_line(facts.defs, ref.def)) {
        return false;
    }
    const auto name = facts.str(facts.defs.qualified_name[ref.def]);
    const auto owner = ws_.strings.find(cpp_parent(name));
    return owner && ws_.names.is_namespace(*owner);
}

Outcome Lookup::by_name(std::string_view text, RefContext context, std::uint32_t enclosing) {
    if (elixir_module_name(text)) {
        return elixir_named(elixir_module(text, enclosing), context);
    }
    if (self_.language == "elixir" && context == RefContext::read) {
        return elixir_attribute(consult(text), enclosing);
    }
    return c_family(self_.language) ? cpp_bare(text, context, enclosing, extract::kNone)
                                    : chain(text, context, enclosing);
}

Outcome Lookup::chain(std::string_view text, RefContext context, std::uint32_t enclosing) {
    if (self_.language == "rust") {
        return rust_outcome(context == RefContext::macro ? rust_macro(text, enclosing)
                                                         : rust_visible(text, context, enclosing));
    }
    if (self_.language == "php" && text.find('\\') != std::string_view::npos) {
        return php_named(text, context, enclosing);
    }
    const auto name = consult(text);
    if (context == RefContext::type || context == RefContext::inherit ||
        context == RefContext::instantiate) {
        if (auto o = InheritedTypes(*this).named(text, context, enclosing); o.certain()) {
            return o; // before the file's and the package's
        }
    }
    if (auto o = local(name, context, enclosing); o.kind != Outcome::Kind::none) {
        return o;
    }
    // `isIP(host)` after `const isIP = require("net").isIP`: the variable is what is called,
    // and hides a function of the name elsewhere.
    const bool may_hold = context == RefContext::call && holds_functions(self_.language);
    const auto variable = [&](const Outcome& o) {
        if (!o.certain()) {
            return false;
        }
        return may_hold_function(
            rec(o.targets.front().file).surface().defs.kind[o.targets.front().def]);
    };
    if (may_hold) {
        if (auto o = local(name, RefContext::read, enclosing); variable(o)) {
            return o;
        }
    }
    if (self_.implicit_self && enclosing != extract::kNone) {
        // `double Circle::area() { return scale(); }`: a bare member of the
        // owner, declared in another file (the header), or one it inherits.
        // A base is itself looked up by name: asking for the owner's members
        // to find a type of this file would recurse into that lookup.
        const bool names_type = context == RefContext::type || context == RefContext::inherit;
        if (const auto owner = owner_of(enclosing);
            owner && (owner->file != file_ || !names_type)) {
            if (auto found = member_of(*owner, text, context, 0); !found.empty()) {
                return self_.language == "ruby"
                           ? ruby().maybe_past(*owner, text, context, enclosing, std::move(found))
                           : Outcome::of(std::move(found), Provenance::resolved);
            }
        }
    }
    if (self_.language == "swift") {
        if (auto o = swift_module(name, context); o.kind != Outcome::Kind::none) {
            return o;
        }
    }
    if (auto o = imported(name, text, context, enclosing); o.kind != Outcome::Kind::none) {
        if (may_hold && !o.found()) {
            auto held = imported(name, text, RefContext::read, enclosing);
            return variable(held) ? held : o;
        }
        return o;
    }
    if (auto o = same_module(name, context); o.kind != Outcome::Kind::none) {
        return o;
    }
    if (auto o = nested(text, context, enclosing); o.kind != Outcome::Kind::none) {
        return o;
    }
    if (self_.language == "csharp") {
        if (auto o = csharp_project_type(name, context, enclosing); o.found()) {
            return o;
        }
    }
    if (self_.language == "ruby" && context == RefContext::call) {
        if (auto o = ruby().of_a_block(name, enclosing); o.kind != Outcome::Kind::none) {
            return o;
        }
    }
    return global(name, context, false, false, enclosing);
}

Outcome Lookup::local(Sid name, RefContext context, std::uint32_t enclosing) {
    const auto program = facts_.quoted_at(at_);
    const auto rows = (program == extract::kNone ? self_.by_name : *self_.quoted).find(name);
    if (rows.empty()) {
        return {};
    }
    const auto& defs = facts_.defs;
    int best_depth = -1;
    std::vector<SymRef> best;
    for (const auto d : rows) {
        ws_.candidates_examined.step(); // each as deep as the file nests
        const auto kind = defs.kind[d];
        const auto parent = defs.parent[d];
        if (!accepts(context, kind) || constructor_unmeant(self_, d, context) ||
            !same_language(SymRef{file_, d}) ||
            facts_.quoted_at(defs.name_range[d].bytes.begin) != program) {
            continue;
        }
        if (is_member(facts_, d) &&
            (parent == extract::kNone || !bare_reaches_members(parent, enclosing))) {
            continue;
        }
        if (self_.language == "php" && context == RefContext::read && in_class(facts_, d)) {
            continue; // `TOP` is a constant of the namespace; a class's is `self::TOP`
        }
        if (!visible_from(scope_in(facts_, seen_in(facts_, d), program), enclosing) ||
            (self_.language == "csharp" &&
             detail::csharp_outside_namespace(facts_, d, enclosing)) ||
            (self_.language == "python" &&
             python_class_skipped(defs, enclosing, [&](std::uint32_t p) { return p == parent; }))) {
            continue;
        }
        int depth = 0;
        for (auto p = parent; p != extract::kNone; p = defs.parent[p]) {
            ++depth;
        }
        if (depth > best_depth) {
            best.clear();
            best_depth = depth;
        }
        if (depth == best_depth) {
            best.push_back({file_, d});
        }
    }
    auto o = Outcome::of(std::move(best), Provenance::resolved);
    ClosedSets(*this).of_scope(o, enclosing);
    return o;
}

Outcome Lookup::same_module(Sid name, RefContext context) {
    // A package is a directory in Go, and in the JVM languages where none is declared:
    // its files share one namespace without importing each other.
    if (!self_.directory_package) {
        return {};
    }
    if (!self_.surface().package.empty() && self_.unseen_names == extract::UnseenNames::package) {
        return jvm_package(name, context);
    }
    std::vector<SymRef> found;
    for (const auto f : ws_.files.in_dir(paths::dirname(ws_.files.path(file_)))) {
        const auto& r = rec(f);
        if (f == file_ || !r.live || r.family != self_.family) {
            continue;
        }
        if (const auto rows = r.exports.find(name); !rows.empty()) {
            for (const auto d : rows) {
                ++ws_.candidates_examined;
                if (accepts(context, r.surface().defs.kind[d]) && !is_member(r.surface(), d)) {
                    found.push_back({f, d});
                }
            }
        }
    }
    return Outcome::of(std::move(found), Provenance::resolved);
}

Outcome Lookup::global(Sid name, RefContext context, bool member, bool instance_only,
                       std::uint32_t enclosing) {
    const auto entries = ws_.names.by_name(name);
    Outcome o;
    std::vector<SymRef> found;
    if (member) {
        SharedPackages(*this).guess(ws_.strings.str(name), context, found);
    }
    if (entries.empty() && found.empty()) {
        o.kind = Outcome::Kind::parked;
        return o;
    }
    const bool ruby_top = self_.language == "ruby" && !member && context != RefContext::call &&
                          ruby_constant(ws_.strings.str(name));
    if (ruby_top) {
        if (auto home = ruby().autoloaded(name, context, enclosing); home.found()) {
            return home;
        }
    }
    // Bounded work per reference whatever the bucket size: a name defined
    // hundreds of times is over the cap before any entry is inspected.
    if (entries.size() > std::size_t{4} * kCandidateCap) {
        o.kind = Outcome::Kind::over_cap;
        o.count = static_cast<std::uint32_t>(entries.size());
        return o;
    }
    // C has no methods: `s->get(s)` calls what the field `get` points to.
    const bool pointer = member && context == RefContext::call && self_.language == "c";
    bool certain = true;
    for (const auto& e : entries) {
        ++ws_.candidates_examined;
        // What a function declares is seen in it alone: a field of a table test's struct.
        const bool here = !e.global && member && e.ref.file == file_ &&
                          visible_from(facts_.defs.parent[e.ref.def], enclosing);
        if (e.family != self_.family || !(e.global || here) || !reachable(e) ||
            !(pointer ? e.kind == DefKind::field : accepts(context, e.kind)) || !same_language(e)) {
            continue;
        }
        if (constructor_unmeant(rec(e.ref.file), e.ref.def, context) ||
            (member && !SharedPackages(*this).may_reach(e))) {
            continue;
        }
        if (is_member(rec(e.ref.file).surface(), e.ref.def) != member &&
            !(member && e.kind == DefKind::function)) {
            continue; // bare names never land on members; `x.m` lands on members or functions
        }
        if ((rust_value_ && !rust_reaches(e, context)) ||
            (member && self_.language == "ruby" && ruby().refuses(e.ref))) {
            continue;
        }
        if (!member && e.kind == DefKind::enum_member && names_constants_whole(self_.language) &&
            in_class(rec(e.ref.file).surface(), e.ref.def)) {
            continue; // `red` is no `Color.red`: local() has those of the types around
        }
        if (member && self_.members_only &&
            ((e.kind == DefKind::function && !in_class(rec(e.ref.file).surface(), e.ref.def)) ||
             namespace_function(e.ref))) {
            continue; // C++ `x.f()` / `x->f()` is a member: never a free function
        }
        if (!member && context == RefContext::call && self_.language == "cpp" &&
            cpp().unit().complete() && in_namespace(rec(e.ref.file).surface(), e.ref.def)) {
            continue; // the whole unit was searched: no scope of the call shows it
        }
        // A C# extension method is static, and called on an instance.
        if (instance_only && rec(e.ref.file).is_static(e.ref.def) &&
            (rec(e.ref.file).surface().defs.modifiers[e.ref.def] & extract::modifier::receiver) ==
                0) {
            continue;
        }
        const auto reach = member ? Reach::yes : unseen(e, enclosing);
        if (reach == Reach::no) {
            continue;
        }
        certain = certain && reach == Reach::yes;
        found.push_back(e.ref);
    }
    if (ruby_top) {
        ruby().prefer_home(ws_.strings.str(name), found);
        certain = certain && !ruby().library_may_have(ws_.strings.str(name), enclosing);
    }
    certain = cpp_entities(found) || certain;
    o = Outcome::of(std::move(found), Provenance::name_unique);
    if (!certain && o.certain()) {
        o.demote();
    }
    if (o.kind == Outcome::Kind::none) {
        o.kind = Outcome::Kind::parked;
    } else if (member && o.kind == Outcome::Kind::resolved) {
        // A unique name behind an untyped receiver is still a guess.
        o.kind = Outcome::Kind::candidates;
        o.provenance = Provenance::heuristic;
    }
    return o;
}

} // namespace ulsp::analysis::resolve
