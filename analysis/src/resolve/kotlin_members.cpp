// A Kotlin member reached through a path of nested types (`Outer.Inner.f`).
#include "lookup.hpp"

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

bool class_like(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type ||
           kind == DefKind::module;
}

} // namespace

Outcome Lookup::kotlin_qualified_member(std::string_view type, std::string_view member,
                                        RefContext context, std::uint32_t enclosing) {
    const auto first_dot = type.find('.');
    const auto first = type.substr(0, first_dot);
    const auto lexical = by_name(first, RefContext::type, enclosing);
    if (lexical.certain() && lexical.provenance == Provenance::resolved) {
        auto owner = lexical.targets.front();
        for (auto rest = type.substr(first_dot + 1); !rest.empty();) {
            const auto dot = rest.find('.');
            const auto nested = member_of(owner, rest.substr(0, dot), RefContext::type, 0);
            if (nested.size() != 1) {
                Outcome parked;
                parked.kind = Outcome::Kind::parked;
                return parked;
            }
            owner = nested.front();
            if (dot == std::string_view::npos) {
                break;
            }
            rest.remove_prefix(dot + 1);
        }
        auto result = Outcome::of(member_of(owner, member, context, 0), Provenance::heuristic);
        if (result.kind == Outcome::Kind::none) {
            result.kind = Outcome::Kind::parked;
        }
        return result;
    }
    // Use the same source-root search and declaration check as Kotlin imports.
    // A qualified annotation cannot be satisfied by the bound short name.
    const auto resolution = resolve_import(
        {.language = self_.language, .importer = ws_.files.path(file_), .spec = type, .bound = {}},
        ws_);
    for (auto& stem : import_stems(type)) {
        stems_.push_back(std::move(stem));
    }
    const auto leaf = consult(type.substr(type.rfind('.') + 1));
    std::vector<SymRef> owners;
    for (const auto file : resolution.targets) {
        const auto& target = rec(file);
        for (const auto row : target.by_name.find(leaf)) {
            ++ws_.candidates_examined;
            if (class_like(target.surface().defs.kind[row]) && target.declares_import(type, row)) {
                owners.push_back({file, row});
            }
        }
    }
    std::vector<SymRef> members;
    if (owners.size() == 1) {
        members = member_of(owners.front(), member, context, 0);
    }
    auto result = Outcome::of(std::move(members), Provenance::heuristic);
    if (result.kind == Outcome::Kind::none) {
        result.kind = Outcome::Kind::parked;
    }
    return result;
}

} // namespace ulsp::analysis::resolve
