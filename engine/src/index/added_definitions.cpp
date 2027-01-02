#include "index/added_definitions.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "index/name_subject.hpp"
#include "index/named_files.hpp"
#include "index/script_exports.hpp"

#include <string_view>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::names_type;

namespace {

/// `this.open = () => 1`.
bool given_to_this(const FileFacts& facts, std::uint32_t def) {
    return analysis::extract::given_to(facts, def) == "this";
}

/// The name of the type that `def` stands in, "" for none.
std::string_view type_around(const DefinitionOf& of) {
    const auto& defs = of.facts->defs;
    auto up = defs.parent[of.def];
    while (up != kNone && !names_type(defs.kind[up])) {
        up = defs.parent[up];
    }
    return up == kNone ? std::string_view{} : of.facts->str(defs.name[up]);
}

} // namespace

bool adds_to_another(const FileFacts& facts, std::uint32_t def) {
    if (!is_script(facts.language)) {
        return false;
    }
    const auto module = facts.ambient_module(def);
    return given_to_this(facts, def) || (module != kNone && facts.defs.parent[def] == module);
}

bool adds_to(const IndexSnapshot& snap, const std::filesystem::path& root,
             const DefinitionOf& added, const DefinitionOf& to) {
    const auto& facts = *added.facts;
    if (!adds_to_another(facts, added.def)) {
        return false;
    }
    if (given_to_this(facts, added.def)) {
        const auto kind = to.facts->defs.kind[to.def];
        const auto type = type_around(added);
        const auto other = type_around(to);
        return (kind == DefKind::method || kind == DefKind::field) && !type.empty() &&
               !other.empty() && related_types(snap, type, other, facts.language);
    }
    const auto module = facts.str(facts.defs.name[facts.ambient_module(added.def)]);
    return ScriptExports(snap, root)
        .of_module(facts, added.file, module, facts.str(facts.defs.name[added.def]))
        .found.contains({to.file, to.def});
}

} // namespace ulsp::indexer
