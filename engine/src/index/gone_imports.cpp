#include "index/gone_imports.hpp"

#include "analysis/extract/file_facts.hpp"
#include "index/index_layout.hpp"
#include "index/name_subject.hpp"
#include "index/type_scopes.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <deque>
#include <iterator>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace ulsp::indexer {
namespace {

using analysis::extract::FileFacts;
using analysis::index::Row;

/// Whether the package of an import that brings `name`, or what is around it, is `spec`:
/// `shop`, `shop.Till` and `shop.Till.open` of the `open` of `shop.Till`.
bool says_whole(std::string_view spec, const GoneName& name) {
    auto said = spec_components(spec);
    if (!said.empty() && (said.back() == "*" || said.back() == "_")) {
        said.pop_back();
    }
    if (said.empty()) {
        return false;
    }
    if (name.package.empty()) {
        return said.back() == name.name || said.back() == name.owner;
    }
    auto whole = spec_components(name.package);
    const auto told = spec_components(name.told.name); // with the package in some languages
    if (told.size() > whole.size() &&
        std::ranges::equal(whole, std::span(told).first(whole.size()))) {
        whole.clear();
    }
    std::ranges::copy(told, std::back_inserter(whole));
    return said.size() <= whole.size() &&
           std::ranges::equal(said, std::span(whole).first(said.size()));
}

/// What statement `import` takes of its module, by the names it has there.
std::vector<std::string_view> members(const FileFacts& facts, std::uint32_t import) {
    const auto& imports = facts.imports;
    std::vector<std::string_view> out;
    for (std::uint32_t k = 0; k < imports.bound_count[import]; ++k) {
        const auto at = imports.first_bound[import] + k;
        const auto exported = at < imports.exported_names.size()
                                  ? facts.str(imports.exported_names[at])
                                  : std::string_view{};
        if (!exported.empty() || facts.language != "python") {
            out.push_back(exported.empty() ? facts.str(imports.bound_names[at]) : exported);
        }
    }
    return out;
}

} // namespace

bool Brought::outside(std::string_view language, std::string_view spec) {
    const auto group = speech(language);
    auto& at = words_[group];
    if (!at) {
        at = std::make_unique<WorkspaceWords>(snap_, root_, group);
    }
    return at->outside(spec, language);
}

bool Brought::by(std::uint32_t file, std::uint32_t import, const GoneName& name) {
    const auto& record = *snap_.files()[file];
    const auto language = record.language();
    const auto& facts = record.extracted->facts();
    const auto spec = facts.str(facts.imports.spec[import]);
    if (says_whole_names(language)) {
        return says_whole(spec, name);
    }
    if (names_file(file, facts, import, name)) {
        return true;
    }
    if (outside(language, spec)) {
        return false;
    }
    const auto files = named(file).of(spec, members(facts, import));
    return files.empty() ||
           std::ranges::any_of(files, [&](std::uint32_t to) { return hands_on(to, name); });
}

/// Whether statement `import` of `file` ends in what an import calls the file that had it, or its
/// directory where that is the package. Not where the rules of the language say that it named
/// another of that name: `from .till import alpha` in mall/ is not of shop/till.py.
bool Brought::names_file(std::uint32_t file, const FileFacts& facts, std::uint32_t import,
                         const GoneName& name) {
    const auto spec = facts.str(facts.imports.spec[import]);
    const auto* rules = snap_.languages().find(facts.language);
    const bool packages = rules != nullptr && rules->rules().receivers.directory_package;
    const bool called = std::ranges::any_of(
        std::array<std::string_view, 2>{name.told.path, name.since}, [&](auto path) {
            const auto directory = directory_of(path);
            return !path.empty() &&
                   (spec_names(spec, path) ||
                    (packages && !directory.empty() &&
                     spec_names(spec,
                                std::string(directory.substr(0, directory.size() - 1)) + ".x")));
        });
    if (!called) {
        return false;
    }
    const auto before = named(file).before(spec, members(facts, import), name.told.path);
    return !before || before->empty() || std::ranges::any_of(*before, [&](std::uint32_t to) {
        return to == kNoIndex || name.was_in(snap_.files()[to]->path);
    });
}

/// Whether `file` may give out what the file of `name` had: it is that one, or imports it, or
/// what imports it. Not where it has one of its own. True where more files are on the way than
/// are looked at: nobody knows then.
bool Brought::hands_on(std::uint32_t file, const GoneName& name) {
    constexpr std::size_t most = 64; // files on the way
    std::deque<std::uint32_t> queue{file};
    std::set<std::uint32_t> seen{file};
    for (std::size_t looked = 0; looked < most && !queue.empty(); ++looked) {
        const auto at = queue.front();
        queue.pop_front();
        const auto& record = *snap_.files()[at];
        if (name.was_in(record.path)) {
            return true;
        }
        if (record.is_config() || defines(at, name.name)) {
            continue;
        }
        const auto& facts = record.extracted->surface();
        for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
            if (names_file(at, facts, i, name)) {
                return true;
            }
        }
        for (const auto next : named(at).all()) {
            if (seen.insert(next).second) {
                queue.push_back(next);
            }
        }
    }
    return !queue.empty();
}

/// Whether `file` declares one called `name` that an import can take.
bool Brought::defines(std::uint32_t file, std::string_view name) const {
    const auto& t = snap_.symbols();
    return std::ranges::any_of(snap_.exact(name), [&](Row row) {
        return snap_.row_file(row) == file && t.name(row) == name && t.parent[row] == kNoIndex;
    });
}

} // namespace ulsp::indexer
