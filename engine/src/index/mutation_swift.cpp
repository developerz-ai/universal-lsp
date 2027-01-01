// What a property wrapper of Swift declares beside the property that has it.
#include "analysis/extract/vocabulary.hpp"
#include "index/file_now.hpp"
#include "index/mutation_safety.hpp"
#include "index/name_syntax.hpp"

#include <string>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::kNone;

bool swift_wrapped(const FileFacts& facts, std::uint32_t def, std::string_view text) {
    const auto begin = facts.defs.range[def].bytes.begin;
    const auto name = facts.defs.name_range[def].bytes.begin;
    return facts.language == "swift" && analysis::extract::holds_value(facts.defs.kind[def]) &&
           text.substr(begin, name - begin).find('@') != std::string_view::npos;
}

std::optional<MutationBlocker> swift_twin(const FileRecord& rec, FactsNow& now,
                                          std::string_view text, const MutationDefinition& from,
                                          std::string_view owner, std::string_view destination,
                                          bool wrapped) {
    const auto made = "_" + std::string(destination);
    const auto backed = destination.substr(destination.starts_with('_') ? 1 : destination.size());
    const bool may_have_made = wrapped && has_word(text, made);
    if (!may_have_made && (backed.empty() || !has_word(text, backed))) {
        return std::nullopt;
    }
    const auto* read = now.of(text);
    if (read == nullptr) {
        return MutationBlocker{"the names of a property wrapper could not be checked", rec.path, 1};
    }
    const auto& facts = *read;
    const auto& defs = facts.defs;
    const auto own = from.facts.defs.name_range[from.def].bytes;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (defs.parent[d] == kNone || facts.str(defs.qualified_name[defs.parent[d]]) != owner ||
            (rec.path == from.path && defs.name_range[d].bytes == own)) {
            continue; // `isOpen` itself, which is to be `_isOpen`, has that name no longer
        }
        const auto name = facts.str(defs.name[d]);
        if ((wrapped && name == made) ||
            (!backed.empty() && name == backed && swift_wrapped(facts, d, text))) {
            return MutationBlocker{"a property wrapper would declare the name of another member",
                                   rec.path, defs.name_range[d].start_line + 1};
        }
    }
    return std::nullopt;
}

} // namespace ulsp::indexer
