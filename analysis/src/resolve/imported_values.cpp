#include "imported_values.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/type_hints.hpp"
#include "lookup.hpp"
#include "records.hpp"
#include "wrappers.hpp"

#include <cstdint>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

std::optional<TypeIn> ImportedValues::named(const TypeIn& at) {
    const auto& file = in_.rec(at.file);
    if (file.unseen_names != extract::UnseenNames::es_module) {
        return std::nullopt;
    }
    // Not consulted: only an import of that file binds such a name.
    const auto name = in_.ws_.strings.find(at.type);
    if (!name || file.imports_by_name.find(*name).empty()) {
        return std::nullopt;
    }
    Lookup there(in_.ws_, at.file, file.surface(), in_.consulted_, in_.stems_);
    there.at_ = at.at;
    there.walks_ = in_.walks_;
    return ImportedValues(there).bound(*name, at);
}

std::optional<TypeIn> ImportedValues::bound(Sid name, const TypeIn& at) {
    auto& ws = in_.ws_;
    const auto value = values_of(ws, in_.imported(name, at.type, RefContext::read, at.enclosing));
    if (const auto def = value.definition(); def && value.provenance == Provenance::resolved) {
        auto type = held(*def);
        const auto& defs = in_.rec(def->file).surface().defs;
        const bool written_out =
            def->def + 1 < defs.size() && defs.parent[def->def + 1] == def->def;
        // `const kit = make({ open() {} })`: what is written in it has a name here, and what `make`
        // gives may have none.
        return type && written_out && !known(*type) ? std::nullopt : type;
    }
    std::vector<std::uint32_t> seen;
    const auto rows = in_.imports_in_view(name, at.enclosing, seen);
    if (rows.size() != 1) {
        return std::nullopt;
    }
    const auto row = rows.front();
    const auto& targets = in_.self_.imports[row].targets;
    const auto item = exported_name(in_.self_, row, name);
    if (item == extract::kWholeModule) {
        return std::nullopt;
    }
    const bool takes = takes_default(in_.self_.surface(), row, item);
    const bool said = takes && in_.says_default(targets);
    if (!said && (takes || item.empty())) {
        return made(targets, takes);
    }
    // `export { default as repo } from "./repo"` of what that one makes: imported() walked there.
    const auto walk = ws.export_walks.find(WalkAsked{
        .files = targets, .name = in_.consult(said ? kDefaultExport : item), .at = extract::kNone});
    return walk == ws.export_walks.end() ? std::nullopt : made(walk->second.made, true);
}

bool ImportedValues::lasts(SymRef value) const {
    const auto& there = in_.rec(value.file);
    const auto kind = there.surface().defs.kind[value.def];
    return may_hold_function(kind) && (there.language != "javascript" || kind != DefKind::variable);
}

std::optional<TypeIn> ImportedValues::held(SymRef value) {
    auto type = lasts(value) ? in_.type_of(value) : std::nullopt;
    return type && type->type != extract::kSelfType ? type : std::nullopt;
}

Outcome ImportedValues::written_in(SymRef value, std::string_view name, RefContext context) {
    const auto& there = in_.rec(value.file);
    if (there.unseen_names != extract::UnseenNames::es_module || !lasts(value)) {
        return {};
    }
    auto found = in_.member_of(value, name, context, 0);
    std::erase_if(found, [&](SymRef member) {
        return member.file != value.file || there.surface().defs.parent[member.def] != value.def;
    });
    return Outcome::of(std::move(found), Provenance::resolved);
}

std::optional<TypeIn> ImportedValues::made(std::span<const FileId> files, bool by_default) {
    in_.consult(extract::kExports); // `default` is consulted where it is asked for
    if (files.size() != 1 || in_.rec(files.front()).made == extract::kNone) {
        return std::nullopt;
    }
    const auto file = files.front();
    const auto& facts = in_.rec(file).surface();
    const auto& aliases = *facts.namespace_aliases;
    const auto row = in_.rec(file).made;
    if (!by_default && facts.str(aliases.name[row]) != extract::kExports) {
        return std::nullopt; // what `require` gives has it as its `default`
    }
    return Wrappers::read(extract::made_of(facts.str(aliases.target[row])),
                          {.type = {}, .file = file, .at = aliases.statement[row].begin});
}

Outcome ImportedValues::of_made(std::span<const FileId> files, bool by_default,
                                std::string_view name, RefContext context) {
    const auto type = made(files, by_default);
    if (!type || in_.walks_ >= Lookup::kMaxWalks) {
        return {};
    }
    Lookup there(in_.ws_, type->file, in_.rec(type->file).surface(), in_.consulted_, in_.stems_);
    there.at_ = type->at;
    there.walks_ = static_cast<std::uint8_t>(in_.walks_ + 1);
    auto o = there.typed({.via = extract::TypeVia::type, .text = type->type}, name, context,
                         extract::kNone);
    const bool proven = o.closed || (o.certain() && o.provenance == Provenance::resolved);
    return proven ? o : Outcome::park();
}

bool ImportedValues::known(const TypeIn& type) {
    if (type.type.starts_with(extract::kInPlace)) {
        return true;
    }
    Lookup there(in_.ws_, type.file, in_.rec(type.file).surface(), in_.consulted_, in_.stems_);
    there.at_ = type.at;
    auto proven = Provenance::resolved;
    return there.type_in(type, proven) && proven == Provenance::resolved;
}

} // namespace ulsp::analysis::resolve
