// The body of a test a macro makes (`TEST_F(Till, Opens) { open_till(5); }`): a member
// function of a class derived from the fixture its head names. The plugin says which heads
// name one (`@test.fixture`).
#include "cpp_lookup.hpp"
#include "lookup.hpp"

namespace ulsp::analysis::resolve {

using extract::RefContext;

CppLookup::Scopes CppLookup::fixture(std::uint32_t test) {
    const auto& facts = rec(root_).surface();
    const auto name = facts.receiver_of(test);
    return name.empty() ? Scopes{}
                        : resolve_path(name, from({.offset = facts.defs.range[test].bytes.begin,
                                                   .enclosing = facts.defs.parent[test]}));
}

CppFound CppLookup::fixture_level(std::uint32_t test, std::string_view name, RefContext context,
                                  const From& at) {
    const auto scopes = fixture(test);
    CppFound out;
    for (const auto& scope : scopes.found) {
        if (!scope.type.empty()) {
            auto found = in_type(scope.type.front(), name, context, at);
            out.inherited = out.inherited || found.inherited;
            merge(out, std::move(found));
        }
    }
    out.uncertain = out.uncertain || scopes.uncertain || scopes.several();
    return out;
}

std::optional<SymRef> CppLookup::fixture_class(std::uint32_t test) {
    const auto scopes = fixture(test);
    if (scopes.uncertain || scopes.found.size() != 1 || scopes.found.front().type.empty()) {
        return std::nullopt;
    }
    bool uncertain = false;
    const auto at = from({.offset = rec(root_).surface().defs.range[test].bytes.begin,
                          .enclosing = rec(root_).surface().defs.parent[test]});
    const auto cls = unaliased(scopes.found.front().type.front(), {}, at, uncertain);
    return !cls || uncertain ? std::nullopt : std::optional(lookup_.cpp_definition(*cls));
}

} // namespace ulsp::analysis::resolve
