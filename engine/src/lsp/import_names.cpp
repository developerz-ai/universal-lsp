#include "lsp/import_names.hpp"

#include <set>
#include <utility>

namespace ulsp::lsp::detail {

std::string_view take_last(std::string_view& path) {
    const auto at = path.find_last_of(kSeparators); // npos + 1 is 0
    const auto name = path.substr(at + 1);
    path = at == std::string_view::npos ? std::string_view{} : path.substr(0, at);
    while (!path.empty() && kSeparators.find(path.back()) != std::string_view::npos) {
        path.remove_suffix(1);
    }
    return name;
}

std::string_view directory_of(std::string_view path) {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

std::optional<Bound> binding(const FileFacts& facts, std::string_view name) {
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.spec.size(); ++i) {
        for (auto b = imports.first_bound[i]; b < imports.first_bound[i] + imports.bound_count[i];
             ++b) {
            if (facts.str(imports.bound_names[b]) == name) {
                const auto original = b < imports.exported_names.size()
                                          ? facts.str(imports.exported_names[b])
                                          : std::string_view{};
                const bool by_default =
                    original.empty() &&
                    (imports.conditional[i] & analysis::extract::Imports::kDefault) != 0;
                return Bound{
                    i, original == analysis::extract::kWholeModule ? std::string_view{} : original,
                    by_default};
            }
        }
    }
    return std::nullopt;
}

std::vector<std::uint32_t> givers(const FileFacts& facts, std::string_view name) {
    const auto& imports = facts.imports;
    std::set<std::pair<std::string_view, std::string_view>> known;
    std::vector<std::uint32_t> out;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        for (auto b = imports.first_bound[i]; b < imports.first_bound[i] + imports.bound_count[i];
             ++b) {
            const auto original = b < imports.exported_names.size()
                                      ? facts.str(imports.exported_names[b])
                                      : std::string_view{};
            if (facts.str(imports.bound_names[b]) == name &&
                known.emplace(facts.str(imports.spec[i]), original).second) {
                out.push_back(i);
            }
        }
    }
    if (facts.language == "rust" && out.size() > 1) {
        out.resize(1);
    }
    return out;
}

bool stands(const indexer::IndexSnapshot& snap, const Source& from, std::string_view name,
            const Bound& bound) {
    if (!from.file || snap.files()[*from.file]->is_config()) {
        return false;
    }
    const auto& record = *snap.files()[*from.file];
    const FileFacts& indexed = record.extracted->surface();
    const auto was = binding(indexed, name);
    return was && was->original == bound.original &&
           indexed.str(indexed.imports.spec[was->import]) ==
               from.facts->str(from.facts->imports.spec[bound.import]);
}

} // namespace ulsp::lsp::detail
