// Which class a base reference names, proven or not: `struct D : B`, `class D(m.B)`,
// `class D < B`.
#include "analysis/resolve/types.hpp"
#include "cpp_paths.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "package_paths.hpp"
#include "python_scopes.hpp"
#include "python_uses.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

namespace {

/// A base being resolved, for as long as this is alive. Not entered: it is already, or too
/// many are.
class OpenBase {
public:
    OpenBase(std::vector<std::uint64_t>& open, std::uint64_t key) : open_(open) {
        // The bound is for a chain too long to be a hierarchy.
        constexpr std::size_t max_open = 64;
        entered_ = open.size() < max_open && std::ranges::find(open, key) == open.end();
        if (entered_) {
            open_.push_back(key);
        }
    }

    OpenBase(const OpenBase&) = delete;
    OpenBase& operator=(const OpenBase&) = delete;
    OpenBase(OpenBase&&) = delete;
    OpenBase& operator=(OpenBase&&) = delete;

    ~OpenBase() {
        if (entered_) {
            open_.pop_back(); // scopes nest, so the last one is this one's
        }
    }

    bool entered() const { return entered_; }

private:
    std::vector<std::uint64_t>& open_;
    bool entered_ = false;
};

} // namespace

std::optional<SymRef> Lookup::proven_base(BaseRow at) {
    ws_.candidates_examined.step(); // a base asked
    // Java alone finds a base through the members of another class (a nested type a static
    // import names), which are looked for only so far up.
    const std::pair key{(std::uint64_t{file_} << 32U) | static_cast<std::uint32_t>(at),
                        self_.language == "java" ? member_depth_ : 0};
    const auto known = ws_.bases_proven.find(key);
    if (known != ws_.bases_proven.end()) {
        return known->second;
    }
    // The one place a cycle of classes and bases has to come back to, in every language.
    const OpenBase open(ws_.bases_open, key.first);
    if (!open.entered()) {
        ++ws_.base_cycles;
        return std::nullopt;
    }
    const auto cycles = ws_.base_cycles;
    const auto here = at_;
    auto base = named_base(self_.base(at));
    at_ = here;
    if (base && self_.language == "cpp") {
        const auto& facts = rec(base->file).surface();
        if (cpp_alias(*base) || cpp_specialized(facts.str(facts.defs.qualified_name[base->def]))) {
            base.reset(); // `Box<int>` may be one written out for `int`
        }
    }
    // Cut short at one that is open further out, it is an answer to that one alone.
    if (ws_.base_cycles == cycles || ws_.bases_open.size() == 1) {
        ws_.bases_proven.emplace(key, base);
    }
    return base;
}

// No class is its own base. C# tells `Till` from `Till<T>` by how many types it takes, which no
// fact says of a base: it is the one of the name in view that is no part of the class, and where
// several are, each may be it, however near another is. In Kotlin an
// `import a.Till` is nearer than the package, where the class itself is. The other languages
// refuse the name there.
std::optional<Outcome> Lookup::namesake(std::string_view of, std::string_view base,
                                        std::uint32_t cls) {
    const bool csharp = self_.language == "csharp";
    if ((!csharp && self_.language != "kotlin") || cls == extract::kNone ||
        !extract::names_type(facts_.defs.kind[cls]) || facts_.str(facts_.defs.name[cls]) != base) {
        return std::nullopt;
    }
    constexpr auto context = extract::RefContext::type;
    const auto name = consult(base);
    const bool named = detail::bound_by_import(ws_, file_, of.empty() ? base : of, cls, consulted_);
    const auto around = facts_.defs.parent[cls];
    if (!csharp) {
        return named && of.empty() ? std::optional(imported(name, base, context, around))
                                   : std::nullopt;
    }
    const SymRef heir{file_, cls};
    std::vector<SymRef> beside; // the other types of the classes around it
    for (auto in = of.empty() ? around : extract::kNone;
         in != extract::kNone && extract::names_type(facts_.defs.kind[in]);
         in = facts_.defs.parent[in]) {
        const auto space = facts_.str(facts_.defs.qualified_name[in]);
        const auto there = ws_.strings.find(std::string(space) + "." + std::string(base));
        if (!there) {
            continue;
        }
        for (const auto& e : ws_.names.by_qname(*there)) {
            ++ws_.candidates_examined;
            if (e.family == self_.family && reachable(e) && accepts(context, e.kind) &&
                e.ref != heir && !detail::parts_of_one(ws_, heir, e.ref) &&
                !detail::of_another_class(ws_, {file_, in}, e.ref, consulted_)) {
                beside.push_back(e.ref);
            }
        }
    }
    const auto whole = of.empty() ? std::string(base) : std::string(of) + "." + std::string(base);
    auto o = detail::csharp_visible_type(ws_, file_, whole, context, cls, std::nullopt, heir);
    if (!beside.empty()) { // no fact says how many types each takes: none hides one further out
        const bool more = o.kind != Outcome::Kind::none;
        beside.insert(beside.end(), o.targets.begin(), o.targets.end());
        o = Outcome::of(std::move(beside), graph::Provenance::resolved);
        if (more) {
            o.demote();
        }
    }
    if (o.kind == Outcome::Kind::none) {
        return Outcome::park(); // a library's
    }
    if (named) {
        o.demote(); // `using Till = Lib.Till;` may be nearer, or `using A = B;`, of `A.Till`
    }
    return o;
}

// `Till`, `Till<T>` and `Till<K, V>` are all called Till, and no fact says which of them a value
// is: where one declares the member, another may have it from the class it is built on, which is
// the first that is named behind its `:`.
bool Lookup::namesake_inherits(SymRef member, std::string_view name, extract::RefContext context) {
    if (member.def == extract::kNone) {
        return false;
    }
    const auto& declaring = rec(member.file);
    const SymRef owner{member.file, declaring.surface().defs.parent[member.def]};
    if (owner.def == extract::kNone) {
        return false;
    }
    const auto called = declaring.def_name[owner.def];
    for (const auto& e : ws_.names.by_qname(declaring.def_qname[owner.def])) {
        ++ws_.candidates_examined;
        if (e.ref == owner || e.family != self_.family || !reachable(e) ||
            !extract::names_type(e.kind) || detail::parts_of_one(ws_, owner, e.ref) ||
            detail::csharp_kin(ws_, file_, e.ref.file) == CSharpProjects::Kin::none) {
            continue;
        }
        const auto& there = rec(e.ref.file);
        const auto bases = there.bases.find(e.ref.def);
        if (bases.empty() || consult(there.base(bases.front()).name) == called) {
            continue; // `Till<T> : Till`: one of these
        }
        Lookup at(ws_, e.ref.file, there.surface(), consulted_, stems_);
        const auto base = at.proven_base(bases.front());
        const auto inherited = base ? find_member(*base, name, context, 1) : std::nullopt;
        if (!inherited || !inherited->empty()) {
            return true;
        }
    }
    return false;
}

std::optional<SymRef> Lookup::named_base(const BaseRef& ref) {
    const auto& facts = self_.surface();
    const auto name = ref.name;
    const auto enclosing = ref.enclosing;
    const auto qualifier = ref.receiver;
    const bool ruby = self_.language == "ruby";
    at_ = ref.begin;
    if (const auto other = namesake(qualifier, name, enclosing)) {
        return other->certain() && other->provenance == graph::Provenance::resolved
                   ? std::optional(other->targets.front())
                   : std::nullopt;
    }
    if (qualifier.empty()) {
        auto provenance = graph::Provenance::resolved;
        if (self_.language == "python" && enclosing != extract::kNone) {
            // Read where the class stands, and an annotation is not (PythonUses::as_bound).
            const auto o = by_name(name, extract::RefContext::inherit,
                                   python_head_scope(facts.defs, enclosing));
            const auto base = o.definition();
            return o.provenance == provenance && base && base->def != extract::kNone ? base
                                                                                     : std::nullopt;
        }
        if (self_.unseen_names == extract::UnseenNames::es_module) {
            const auto context =
                ref.value ? extract::RefContext::instantiate : extract::RefContext::type;
            const auto o = base_of(ws_, by_name(name, context, enclosing), ref.value);
            const auto base = o.provenance == provenance ? o.definition() : std::nullopt;
            // What `const Base = mixin(Till)` gives its classes is not known.
            const bool known =
                base && extract::owns_members(rec(base->file).surface().defs.kind[base->def]);
            return known ? base : std::nullopt;
        }
        // A base is named from the scope around the class: in C++, looked up inside it, finding
        // the base would need the base; in the others what a class inherits is not seen in its
        // own head.
        const bool outside =
            enclosing != extract::kNone &&
            (self_.language == "cpp" || self_.language == "java" || self_.language == "kotlin" ||
             self_.language == "csharp" || self_.language == "scala");
        const auto base =
            type_named(name, outside ? facts.defs.parent[enclosing] : enclosing, provenance);
        // A Ruby constant is one name in the whole program: the only class
        // called that is proof enough.
        return provenance == graph::Provenance::resolved || ruby ? base : std::nullopt;
    }
    if (self_.language == "cpp" || ruby) {
        auto provenance = graph::Provenance::resolved;
        return type_named(cpp_join(qualifier, name),
                          enclosing == extract::kNone ? enclosing : facts.defs.parent[enclosing],
                          provenance);
    }
    if (self_.language == "csharp") {
        // `Lib.Base(0)`: each enclosing namespace outward, as a short name is.
        consult(name);
        if (detail::bound_by_import(ws_, file_, qualifier, enclosing, consulted_)) {
            return std::nullopt; // `using Lib = Other;` may be nearer
        }
        const auto o = detail::csharp_visible_type(ws_, file_,
                                                   std::string(qualifier) + "." + std::string(name),
                                                   extract::RefContext::type, enclosing);
        return o.certain() && o.provenance == graph::Provenance::resolved
                   ? std::optional(o.targets.front())
                   : std::nullopt;
    }
    if (self_.language == "java" || self_.language == "kotlin") {
        // What a class is built on is named from outside it.
        return PackagePaths(*this).base(qualifier, name,
                                        enclosing == extract::kNone ? enclosing
                                                                    : facts.defs.parent[enclosing]);
    }
    if (!sees_by_import()) {
        return std::nullopt;
    }
    const auto receiver = consult(qualifier);
    const auto scope = enclosing == extract::kNone ? enclosing : facts.defs.parent[enclosing];
    std::vector<std::uint32_t> held;
    if (local(receiver, extract::RefContext::read, scope).kind != Outcome::Kind::none ||
        imports_in_view(receiver, scope, held).size() != 1) {
        return std::nullopt;
    }
    auto base = imported_member(receiver, name, extract::RefContext::type, scope);
    if (self_.unseen_names == extract::UnseenNames::es_module) {
        base = base_of(ws_, std::move(base), ref.value);
    }
    if (self_.language == "python") {
        base = PythonUses(*this).member(std::move(base), qualifier, name,
                                        extract::RefContext::inherit, scope);
    }
    return base.provenance == graph::Provenance::resolved ? base.definition() : std::nullopt;
}

} // namespace ulsp::analysis::resolve
