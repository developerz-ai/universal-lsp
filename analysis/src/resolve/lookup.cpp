#include "lookup.hpp"

#include "analysis/extract/csharp_type_identity.hpp"
#include "attribute_names.hpp"
#include "base_order.hpp"
#include "closed_sets.hpp"
#include "companions.hpp"
#include "constructors.hpp"
#include "counted_calls.hpp"
#include "cpp_lookup.hpp"
#include "imports.hpp"
#include "inherited_types.hpp"
#include "kotlin_lookup.hpp"
#include "overloads.hpp"
#include "php_magic.hpp"
#include "providers.hpp"
#include "python_scopes.hpp"
#include "python_super.hpp"
#include "python_uses.hpp"
#include "quoted_programs.hpp"
#include "records.hpp"
#include "ruby_lookup.hpp"

#include <algorithm>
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

KotlinLookup& Lookup::kotlin() {
    if (kotlin_ == nullptr) {
        kotlin_ = std::make_unique<KotlinLookup>(*this);
    }
    return *kotlin_;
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
    // Counts pick an overload over a hierarchy here; elsewhere they say which function is named.
    const bool counted = extract::counts_arguments(self_.language) || self_.language == "swift";
    Call call = call_at(file_, facts_, ref);
    Call* const own = counted && facts_.refs.context[ref] == RefContext::call ? &call : nullptr;
    call_ = own;
    reading_ = reading_of(facts_, ref, self_.language);
    passed_ = counted ? std::nullopt : call.passed;
    miscounted_.clear();
    ws_.behind.clear();
    QuotedPrograms quoted(*this);
    auto o = quoted.closed(ref)         ? quoted.inside(ref)
             : c_family(self_.language) ? cpp_given(ref)
                                        : resolve_reference(ref);
    o = or_behind(ws_, std::move(o), facts_.str(facts_.refs.name[ref]));
    // Of a guess by the name alone nothing is left out, for each of its files would be read.
    if (self_.unseen_names == extract::UnseenNames::es_module && o.alone == Provenance::resolved) {
        // `export { Kit }` at the top of a file hands on the interface as well as the constant.
        const auto context = facts_.refs.context[ref];
        const bool all = context == RefContext::read && call.from == extract::kNone &&
                         facts_.refs.receiver[ref].length == 0;
        if (context == RefContext::inherit) {
            o = base_of(ws_, std::move(o), facts_.refs.base_is_value(ref));
        } else if (!all) {
            o = meant_as(ws_, std::move(o), context);
        }
    }
    add_miscounted(o, miscounted_);
    quoted.hide(ref, o);
    const Overloads overloads(*this);
    overloads.settle(o);
    overloads.or_passed_over(o, ref);
    PhpMagic(*this).doubt(o, ref);
    call_ = nullptr;
    reading_ = Reading::either;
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
    if ((facts_.refs.guarded[ref] != 0 && facts_.refs.context[ref] != RefContext::inherit) ||
        (self_.language == "rust" && (facts_.refs.guarded[ref] != 0 || !rust_handed_on(o)))) {
        o.demote();
    }
    if (facts_.language == extract::kDocument) { // two documents are not one program
        o.demote_if([&](SymRef t) { return t.file != file_; });
    }
    if (self_.language == "swift") {
        limit_to_seen(o);
    }
    if (self_.language == "kotlin") {
        kotlin().limit(o, ref, own);
    }
    return o;
}

Outcome Lookup::resolve_reference(std::uint32_t ref) {
    const auto& refs = facts_.refs;
    const auto context = looked_for_as(refs, ref, self_.unseen_names);
    if (context == RefContext::import || refs.keyword_owner(ref) != nullptr) {
        return {}; // a keyword label binds through keyword_argument only
    }
    if (context == RefContext::association) {
        return ruby().associated(ref);
    }
    const auto text = facts_.str(refs.name[ref]), receiver = facts_.str(refs.receiver[ref]);
    const auto enclosing = scope_of(facts_, ref);
    at_ = refs.range[ref].bytes.begin;
    if (self_.language == "csharp" && csharp_type_context(context)) {
        return csharp_type_reference(ref);
    }
    if (context == RefContext::inherit) {
        if (auto other = namesake(receiver, text, enclosing)) {
            return *std::move(other);
        }
    }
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
    if (receiver.starts_with(extract::kProvided)) {
        return Providers(*this).handed(text, refs.enclosing[ref]);
    }
    if (receiver == extract::kLeftOperand) {
        return by_name(text, context, enclosing);
    }
    if (!receiver.empty() && context == RefContext::type &&
        self_.unseen_names == extract::UnseenNames::es_module) {
        return member(receiver, false, text, context, enclosing, {}); // `x: api.Store`
    }
    const auto key = csharp_receiver_identity(ref);
    if (!receiver.empty() || !key.empty()) {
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
        const bool told =
            !written_by_others(ws_, file_, refs.receiver_type[ref].offset, members, consulted_);
        const auto held = [&](std::string_view word) {
            const auto around = bindings_around(consult(word), enclosing);
            return facts_.binding_at(around, enclosing, at_).visible ||
                   variable_named(word, enclosing);
        };
        const bool csharp = self_.language == "csharp";
        const auto receiver_head = receiver.substr(0, receiver.find('.'));
        const bool path = refs.receiver_is_path[ref] != 0 &&
                          !(reading_ == Reading::method && held(receiver)) &&
                          !(csharp && held(receiver_head));
        const auto member_context = setter ? RefContext::call : context;
        if (key.starts_with(extract::kCSharpInstance)) {
            const auto instance = key.substr(extract::kCSharpInstance.size());
            const auto old_reading = std::exchange(reading_, Reading::value);
            auto out = typed({extract::TypeVia::type, instance}, called, member_context, enclosing);
            reading_ = old_reading;
            return out;
        }
        const auto key_head = key.substr(0, key.find('.'));
        const bool own = csharp && (receiver == "this" || receiver == "base");
        if (!own && !key.empty() && told &&
            (!key_head.ends_with("`0") || key.starts_with("global::") ||
             !held(key_head.substr(0, key_head.size() - 2)))) {
            auto o = csharp_static_member(key, called, member_context, enclosing);
            if (o.kind != Outcome::Kind::none) {
                return o;
            }
        }
        const bool shadowed =
            csharp && held(receiver_head) &&
            (type == receiver || type == key || extract::name_itself(type) == receiver);
        const auto known = told && !shadowed ? type : extract::kUndecided;
        const auto hint = own ? TypeHint{} : TypeHint{refs.receiver_via[ref], known};
        ws_.other_side.clear();
        auto o = or_other_side(ws_, member(receiver, path, called, member_context, enclosing, hint),
                               called);
        if (self_.language == "ruby") {
            ruby().class_call(ref, receiver, o);
            ruby().instance_call(o); // `self.f`
        }
        if (self_.language == "python") {
            if (receiver == "super") {
                o.demote(); // Python refuses the order of its classes, or one is not here
                if (const auto owner = owner_of(enclosing); owner && !o.found()) {
                    return PythonUses(*this).or_above(o, *owner, called, context);
                }
            } else if (!o.found()) {
                return PythonUses(*this).or_inherited(
                    std::move(o),
                    refs.receiver_via[ref] == extract::TypeVia::type ? type : receiver, called,
                    context, enclosing);
            }
        }
        return o;
    }
    if (parameter_bound(text, context, enclosing)) {
        return {};
    }
    if (self_.language == "ruby" && context == RefContext::call) {
        const auto owner = owner_of(enclosing);
        auto o = owner ? ruby().self_call(*owner, text, context, rec(file_).is_static(enclosing))
                       : Outcome{};
        if (o.kind == Outcome::Kind::none) {
            o = by_name(text, context, enclosing);
            if (owner) {
                ruby().instance_call(o);
            }
        }
        ruby().bare_call(o, facts_.str(refs.receiver_type[ref]));
        return o;
    }
    if (c) {
        return cpp_bare(text, context, enclosing,
                        context == RefContext::call ? ref : extract::kNone);
    }
    if (self_.language == "kotlin" && (context == RefContext::call || context == RefContext::read ||
                                       context == RefContext::write)) {
        if (auto o = kotlin().of_lambdas(text, context, enclosing); o.found()) {
            return o;
        }
    }
    if (context == RefContext::decorate && !self_.attribute_suffix.empty()) {
        return named_attribute(*this, ws_, text, self_.attribute_suffix, enclosing);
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
    if (self_.language == "ruby" && ruby().unseen_test(e.ref.file)) {
        return false;
    }
    if (e.ref.file == file_ || !ws_.file_local(e)) {
        return true;
    }
    const auto& there = rec(e.ref.file);
    // A header's internal-linkage definitions belong to whoever includes it.
    return there.header && e.family == self_.family &&
           cpp().unit().first(e.ref.file, 0).has_value() &&
           cpp().visible(e.ref.file, there.surface().defs.name_range[e.ref.def].bytes.end, at_);
}

Outcome Lookup::by_name(std::string_view text, RefContext context, std::uint32_t enclosing) {
    if (self_.language == "csharp" && csharp_type_context(context)) {
        return csharp_written_type(text, context, enclosing);
    }
    if (elixir_module_name(text)) {
        return elixir_named(elixir_module(text, enclosing), context);
    }
    if (self_.language == "elixir" && context == RefContext::read) {
        return elixir_attribute(consult(text), enclosing);
    }
    if (self_.language == "scala") {
        return Companions(ws_).meant(chain(text, context, enclosing), context);
    }
    if (self_.language == "python") {
        return PythonUses(*this).as_bound(chain(text, context, enclosing), text, context,
                                          enclosing);
    }
    if (c_family(self_.language)) {
        return cpp_bare(text, context, enclosing, extract::kNone);
    }
    auto o = chain(text, context, enclosing);
    if (self_.language == "csharp" && context == RefContext::read) {
        return csharp_read_name(text, enclosing, std::move(o));
    }
    const bool script = self_.unseen_names == extract::UnseenNames::es_module;
    return script && context == RefContext::call ? meant_as(ws_, std::move(o), context) : o;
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
    const bool of_type = context == RefContext::type || context == RefContext::inherit;
    auto inherited = of_type || context == RefContext::instantiate
                         ? InheritedTypes(*this).named(text, context, enclosing)
                         : Outcome{};
    if (inherited.certain()) {
        return inherited; // before the file's and the package's
    }
    // A name found that the call cannot mean hides none further out that it can.
    const Overloads overloads(*this);
    Outcome refused;
    const auto ends = [&](const Outcome& o) {
        return refused.found() ? o.found() && !overloads.refuses(o) : o.kind != Outcome::Kind::none;
    };
    auto own = local(name, context, enclosing);
    // `interface Till {}`, `type Till = ..`: what `new Till()` makes may be imported.
    const bool script = self_.unseen_names == extract::UnseenNames::es_module;
    const bool type_alone = script && of_value(context) && own.found() &&
                            std::ranges::none_of(own.targets, [&](SymRef t) {
                                return extract::names_value(facts_.defs.kind[t.def]);
                            });
    if (own.kind != Outcome::Kind::none && !type_alone) {
        if (context != RefContext::call || !overloads.refuses(own)) {
            return own;
        }
        if (auto past = overloads.further(own, text); past.kind != Outcome::Kind::none) {
            return past;
        }
        refused = own;
    }
    // `isIP(host)` after `const isIP = require("net").isIP`: the variable is what is called,
    // and hides a function of the name elsewhere.
    const bool may_hold = context == RefContext::call && holds_functions(self_.language);
    const auto held = [&](Outcome o) { return script ? values_of(ws_, std::move(o)) : o; };
    const auto variable = [&](const Outcome& o) {
        if (!o.certain()) {
            return false;
        }
        return may_hold_function(
            rec(o.targets.front().file).surface().defs.kind[o.targets.front().def]);
    };
    if (may_hold) {
        if (auto o = held(local(name, RefContext::read, enclosing)); variable(o)) {
            return o;
        }
    }
    if (self_.implicit_self && enclosing != extract::kNone) {
        // `double Circle::area() { return scale(); }`: a bare member of the
        // owner, declared in another file (the header), or one it inherits.
        // A base is itself looked up by name: asking for the owner's members
        // to find a type of this file would recurse into that lookup.
        if (const auto owner = owner_of(enclosing); owner && (owner->file != file_ || !of_type)) {
            if (auto found = member_of(*owner, text, context, 0); !found.empty()) {
                auto o = self_.language == "ruby"
                             ? ruby().maybe_past(*owner, text, context, enclosing, std::move(found))
                         : of_type && inherited.found()
                             ? inherited // Swift: which type the extension is of is not proven
                             : Outcome::of(std::move(found), Provenance::resolved);
                if (context != RefContext::call || !overloads.refuses(o)) {
                    return o;
                }
                if (!refused.found()) {
                    refused = std::move(o);
                }
            }
            if (call_ != nullptr && call_->of_library) {
                return Outcome::park();
            }
        }
    }
    if (self_.language == "swift") {
        if (auto o = swift_module(name, context); ends(o)) {
            return o;
        }
    }
    if (auto o = imported(name, text, context, enclosing); ends(o)) {
        if (may_hold && !o.found()) {
            auto value = held(imported(name, text, RefContext::read, enclosing));
            return variable(value) ? value : o;
        }
        return o;
    }
    if (auto o = same_module(name, context); ends(o)) {
        return o;
    }
    if (auto o = nested(text, context, enclosing); ends(o)) {
        return o;
    }
    if (type_alone) {
        return own;
    }
    if (self_.language == "csharp") {
        if (auto o = csharp_project_type(name, context, enclosing); o.found()) {
            return o;
        }
    }
    if (refused.found()) {
        return refused;
    }
    if (self_.language == "ruby" && context == RefContext::call) {
        if (auto o = ruby().of_a_block(name, enclosing); o.kind != Outcome::Kind::none) {
            return o;
        }
    }
    if (self_.language == "csharp" && context == RefContext::call && enclosing != extract::kNone &&
        owner_of(enclosing)) {
        return Outcome::park(); // no static import or member of this receiver supplied the call
    }
    return global(name, context, false, false, enclosing);
}

} // namespace ulsp::analysis::resolve
