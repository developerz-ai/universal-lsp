#include "index/mutation_safety.hpp"

#include "engine/core/hash.hpp"
#include "engine/index/name_uses.hpp"
#include "index/file_text.hpp"

#include <map>
#include <set>
#include <vector>

namespace ulsp::indexer {

using analysis::index::Row;

std::string MutationBlocker::message() const {
    return reason + " at " + path + ':' + std::to_string(line);
}

std::optional<MutationBlocker> mutation_blocker(const IndexSnapshot& snap,
                                                std::span<const MutationDefinition> definitions,
                                                std::optional<std::string_view> destination,
                                                const NameScan& scan) {
    for (const MutationDefinition& each : definitions) {
        if (const auto* language = snap.languages().find(each.facts.language)) {
            if (auto reason = mutation_hook(*language, each, destination, scan.stop)) {
                return reason;
            }
        }
    }
    return mutation_uses(snap, definitions, scan, destination);
}

std::optional<MutationBlocker> mutation_blocker(const IndexSnapshot& snap,
                                                std::span<const std::uint32_t> family,
                                                std::optional<std::string_view> destination,
                                                const NameScan& scan) {
    std::set<Row> rows;
    for (const auto node : family) {
        for (const auto part : snap.graph().entity(node)) {
            rows.insert(snap.graph().ref(part).row);
        }
    }
    std::map<std::uint32_t, FileText> texts;
    std::vector<MutationDefinition> definitions;
    for (const Row row : rows) {
        const auto file = snap.row_file(row);
        const auto& rec = *snap.files()[file];
        const FileText& text = texts.try_emplace(file, scan, rec.path).first->second;
        if (!text.present()) {
            return MutationBlocker{"mutation evidence could not be read", rec.path, 1};
        }
        if (core::hash128(text.view()) != rec.content) {
            return MutationBlocker{"definition changed since it was indexed", rec.path, 1};
        }
        definitions.push_back({rec.extracted->facts(), snap.row_def(row), rec.path, text.view()});
    }
    return mutation_blocker(snap, definitions, destination, scan);
}

} // namespace ulsp::indexer
