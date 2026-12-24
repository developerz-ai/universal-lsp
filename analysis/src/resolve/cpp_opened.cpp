// Namespaces a macro opens: `LIB_BEGIN` for `namespace lib {`. A file is read without what
// its macros stand for, so what such a file declares in `lib` is filed as if in no namespace,
// and `lib::f` finds it there: behind a use of the macro, and before what ends the namespace.
#include "cpp_lookup.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;

CppFound CppLookup::in_scope(const Scope& scope, std::string_view name, RefContext context,
                             const From& at) {
    if (!scope.type.empty()) {
        return in_type(scope.type.front(), name, context, at);
    }
    auto found = in_namespace(scope.space, name, context, at);
    if (scope.opener) {
        std::erase_if(found.targets, [&](SymRef t) { return !behind(t, *scope.opener); });
        found.hidden = false; // said of no place
    }
    return found;
}

CppLookup::Scopes CppLookup::behind(Scopes scopes, Sid opener) const {
    const auto opened = [&](const Scope& scope) {
        if (scope.opener) {
            return true; // `v1` of `namespace lib { inline namespace v1 {`
        }
        if (!scope.type.empty()) {
            return behind(scope.type.front(), opener);
        }
        const auto name = ws_.strings.find(scope.space);
        return name && std::ranges::any_of(ws_.names.by_qname(*name), [&](const NameEntry& e) {
                   return e.kind == DefKind::module && in_unit(e.ref.file) && behind(e.ref, opener);
               });
    };
    std::erase_if(scopes.found, [&](const Scope& scope) { return !opened(scope); });
    for (auto& scope : scopes.found) {
        if (scope.type.empty()) {
            scope.opener = scope.opener ? scope.opener : opener;
        }
    }
    return scopes;
}

bool CppLookup::macro_does(std::string_view use, char does) const {
    const auto name = ws_.strings.find(does + std::string(use.substr(1)));
    return name && std::ranges::any_of(ws_.cpp_names.by_name(*name, CppName::Kind::alias),
                                       [&](const CppName& e) { return in_unit(e.file); });
}

std::vector<std::string_view> CppLookup::openers(FileId file, std::uint32_t at) const {
    const auto& facts = rec(file).surface();
    const auto& aliases = *facts.namespace_aliases;
    std::vector<std::string_view> open;
    for (std::size_t i = 0; i < aliases.size() && aliases.statement[i].begin < at; ++i) {
        ws_.candidates_examined.step();
        const auto use = facts.str(aliases.name[i]);
        if (!use.starts_with('#')) {
            continue;
        }
        if (macro_does(use, '{')) {
            open.push_back(use);
        } else if (!open.empty() && macro_does(use, '}')) {
            open.pop_back();
        }
    }
    return open;
}

bool CppLookup::behind(SymRef def, Sid opener) const {
    const auto at = rec(def.file).surface().defs.name_range[def.def].bytes.begin;
    const auto open = openers(def.file, at);
    return std::ranges::find(open, ws_.strings.str(opener)) != open.end();
}

bool CppLookup::together(SymRef def, const From& at) const {
    const auto place = rec(def.file).surface().defs.name_range[def.def].bytes.begin;
    return openers(def.file, place) == openers(at.file, at.offset);
}

} // namespace ulsp::analysis::resolve
