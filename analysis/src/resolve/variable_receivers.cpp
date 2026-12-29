// A receiver spelled like a class that may be a variable instead. Java reads
// `Repo.create()` as the class's static method only when no variable named
// `Repo` is in scope (JLS 6.5.2); in Kotlin and Scala a property of an implicit receiver
// comes before an imported or same-package class. A field the class inherits,
// or one a Java static import brings in, wins over the class: never certain.
// A static import of only a method of the name leaves the class.
#include "lookup.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::RefContext;

namespace {

/// While it lives a read is of anything: what stands before Java's `::` is no method.
class OfAnything {
public:
    explicit OfAnything(Reading& reading)
        : reading_(reading), was_(std::exchange(reading, Reading::either)) {}

    ~OfAnything() { reading_ = was_; }

    OfAnything(const OfAnything&) = delete;
    OfAnything& operator=(const OfAnything&) = delete;

private:
    Reading& reading_;
    Reading was_;
};

} // namespace

bool Lookup::variable_named(std::string_view text, std::uint32_t enclosing) {
    const bool java = self_.language == "java";
    if (!java && self_.language != "kotlin" && self_.language != "scala") {
        return false;
    }
    const OfAnything reading(reading_);
    const auto name = consult(text);
    // This file's own local, parameter or field: its binding decides elsewhere.
    if (facts_.binding_at(bindings_around(name, enclosing), enclosing, at_).row) {
        return false;
    }
    const auto values = [&](std::span<const SymRef> found) {
        return std::ranges::any_of(found, [&](SymRef m) {
            return extract::holds_value(rec(m.file).surface().defs.kind[m.def]);
        });
    };
    if (java) {
        // `import static shop.Holder.Repo;` of a field, or of what nothing
        // indexes; a method of the name is no variable (JLS 6.5.2).
        std::vector<std::uint32_t> held;
        for (const auto row : imports_in_view(name, enclosing, held)) {
            const auto spec = self_.surface().str(self_.surface().imports.spec[row]);
            if (!spec.starts_with("static ")) {
                continue;
            }
            const auto& imp = self_.imports[row];
            if (imp.external) {
                return true;
            }
            // A field it found, or nothing it found (a member of an unindexed base).
            const auto type = spec.substr(7, spec.rfind('.') - 7);
            const auto read = java_static_members(imp.targets, type, text, RefContext::read);
            if (values(read) ||
                (read.empty() &&
                 java_static_members(imp.targets, type, text, RefContext::call).empty())) {
                return true;
            }
        }
        // `import static shop.Holder.*;` of an indexed class with a field of the name.
        for (const auto row : self_.wildcard_imports) {
            const auto& imp = self_.imports[row];
            const auto spec = self_.surface().str(self_.surface().imports.spec[row]);
            if (spec.starts_with("static ") && !imp.external &&
                values(java_static_members(imp.targets, imp.original, text, RefContext::read))) {
                return true;
            }
        }
    }
    // A field of a class around the name, its own or inherited from an indexed base.
    const auto& defs = facts_.defs;
    for (auto p = enclosing; p != extract::kNone; p = defs.parent[p]) {
        if (!extract::names_type(defs.kind[p])) {
            continue;
        }
        if (const auto found = find_member({file_, p}, text, RefContext::read, 0);
            found && values(*found)) {
            return true;
        }
    }
    return false;
}

/// A parameter or a typed local of the functions around `enclosing` has the name.
bool Lookup::held_in_function(std::string_view name, std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    for (auto d = enclosing; d != extract::kNone; d = defs.parent[d]) {
        if (facts_.parameter(d, name) != extract::kNone) {
            return true;
        }
    }
    const auto seen = facts_.binding_at(bindings_around(consult(name), enclosing), enclosing, at_);
    if (!seen.row) {
        return false;
    }
    const auto scope = facts_.bindings.scope[*seen.row];
    return scope != extract::kNone && extract::callable(defs.kind[scope]);
}

} // namespace ulsp::analysis::resolve
