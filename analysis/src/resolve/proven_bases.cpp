// Which class a base reference names, proven or not: `struct D : B`, `class D(m.B)`,
// `class D < B`.
#include "analysis/resolve/types.hpp"
#include "cpp_paths.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "package_paths.hpp"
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

std::optional<SymRef> Lookup::named_base(const BaseRef& ref) {
    const auto& facts = self_.surface();
    const auto name = ref.name;
    const auto enclosing = ref.enclosing;
    const auto qualifier = ref.receiver;
    const bool ruby = self_.language == "ruby";
    if (qualifier.empty()) {
        auto provenance = graph::Provenance::resolved;
        at_ = ref.begin;
        if (self_.language == "python" && enclosing != extract::kNone) {
            // Read where the class stands, and an annotation is not (PythonUses::as_bound).
            const auto o = by_name(name, extract::RefContext::inherit, enclosing);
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
        at_ = ref.begin;
        auto provenance = graph::Provenance::resolved;
        return type_named(cpp_join(qualifier, name),
                          enclosing == extract::kNone ? enclosing : facts.defs.parent[enclosing],
                          provenance);
    }
    if (self_.language == "csharp") {
        // `Lib.Base(0)`: each enclosing namespace outward, as a short name is.
        at_ = ref.begin;
        consult(name);
        const auto o = detail::csharp_visible_type(ws_, file_,
                                                   std::string(qualifier) + "." + std::string(name),
                                                   extract::RefContext::type, enclosing);
        return o.certain() && o.provenance == graph::Provenance::resolved
                   ? std::optional(o.targets.front())
                   : std::nullopt;
    }
    if (self_.language == "java" || self_.language == "kotlin") {
        // What a class is built on is named from outside it.
        at_ = ref.begin;
        return PackagePaths(*this).base(qualifier, name,
                                        enclosing == extract::kNone ? enclosing
                                                                    : facts.defs.parent[enclosing]);
    }
    if (!sees_by_import()) {
        return std::nullopt;
    }
    const auto receiver = consult(qualifier);
    const auto scope = enclosing == extract::kNone ? enclosing : facts.defs.parent[enclosing];
    at_ = ref.begin;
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
