#include "index/script_exports.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <ranges>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::kWholeModule;

namespace {

constexpr std::string_view default_export = "default";

/// Whether the file defines `name` at its top, as `exports.name = ...` does; `exported`: and says
/// that it is exported.
bool defines(const FileFacts& facts, std::string_view name, bool exported) {
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto up = defs.parent[d];
        // Not `api.open = ...`.
        const auto owner = owner_part(facts.str(defs.qualified_name[d]));
        if (facts.str(defs.name[d]) == name && facts.ambient_module(d) == kNone &&
            (up == kNone || facts.str(defs.name[up]) == module_function) &&
            (owner.empty() || owner == module_function) &&
            (!exported || (defs.modifiers[d] & analysis::extract::modifier::exported) != 0)) {
            return true;
        }
    }
    return false;
}

bool hands_on_whole(const FileFacts& facts, std::uint32_t import) {
    return facts.imports.reexport[import] != 0 && facts.imports.bound_count[import] == 0;
}

} // namespace

std::string_view exported_item(const FileFacts& facts, std::uint32_t import, std::uint32_t at) {
    const auto& imports = facts.imports;
    const auto exported = facts.str(imports.exported_names[at]);
    const bool by_default =
        (imports.conditional[import] & analysis::extract::Imports::kDefault) != 0;
    return !exported.empty() ? exported : by_default ? default_export : kWholeModule;
}

std::set<Exported> ScriptExports::of(const FileFacts& facts, std::uint32_t file,
                                     std::uint32_t import, std::string_view item) {
    follow(facts, file, import, item);
    while (!next_.empty()) {
        const auto [there, name] = next_.back();
        next_.pop_back();
        look(there, name);
    }
    return std::move(found_);
}

void ScriptExports::follow(const FileFacts& facts, std::uint32_t file, std::uint32_t import,
                           std::string_view item) {
    auto& named = named_.try_emplace(file, snap_, file, root_).first->second;
    for (const auto there : named.of(facts.str(facts.imports.spec[import]))) {
        if (asked_.emplace(there, item).second) {
            next_.emplace_back(there, item);
        }
    }
}

void ScriptExports::look(std::uint32_t file, std::string_view item) {
    const auto& record = *snap_.files()[file];
    if (!is_script(record.language())) {
        return; // `import Till from './Till.vue'`
    }
    const FileFacts& facts = record.extracted->surface();
    const auto& imports = facts.imports;
    if (item == kWholeModule) {
        found_.insert({file, item});
        return;
    }
    // Follows what is imported as `name` for all of the file, or handed on by that name.
    const auto taken = [&](std::string_view name, bool handed_on) {
        bool any = false;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto at = imports.first_bound[i] + k;
                if ((imports.reexport[i] != 0) == handed_on && imports.bound_visible[at].empty() &&
                    facts.str(imports.bound_names[at]) == name) {
                    follow(facts, file, i, exported_item(facts, i, at));
                    any = true;
                }
            }
        }
        return any;
    };
    const auto& own = *facts.namespace_aliases; // `export { open as run }`, `export default open`
    bool said = false;
    for (std::uint32_t a = 0; a < own.size(); ++a) {
        if (facts.str(own.name[a]) != item) {
            continue;
        }
        const auto target = facts.str(own.target[a]);
        said = true;
        if (defines(facts, target, false)) {
            found_.insert({file, target});
        } else {
            taken(target, false);
        }
    }
    if (said || taken(item, true) || item == default_export) { // which no `export *` hands on
        return;
    }
    const bool stars = std::ranges::any_of(std::views::iota(0U, imports.size()),
                                           [&](auto i) { return hands_on_whole(facts, i); });
    if (defines(facts, item, false)) {
        // Of a file with an `export *` one that is not exported is not what an import takes.
        if (!stars || defines(facts, item, true)) {
            found_.insert({file, item});
        }
        return;
    }
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        if (hands_on_whole(facts, i)) {
            follow(facts, file, i, item);
        }
    }
}

} // namespace ulsp::indexer
