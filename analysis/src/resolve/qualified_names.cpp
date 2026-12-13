#include "qualified_names.hpp"

#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

std::span<const NameEntry> find(const FlatMap<Sid, std::vector<NameEntry>>& map, Sid key) {
    const auto it = map.find(key);
    return it == map.end() ? std::span<const NameEntry>{} : std::span<const NameEntry>(it->second);
}

void erase_file(FlatMap<Sid, std::vector<NameEntry>>& map, Sid key, FileId file) {
    const auto it = map.find(key);
    if (it == map.end()) {
        return;
    }
    std::erase_if(it->second, [file](const NameEntry& e) { return e.ref.file == file; });
    if (it->second.empty()) {
        map.erase(it);
    }
}

} // namespace

bool Lookup::cpp_member_using(SymRef owner, std::string_view name,
                              const std::vector<SymRef>& found) const {
    const auto& facts = rec(owner.file).surface();
    const auto span = facts.defs.range[owner.def].bytes;
    for (std::size_t i = 0; i < facts.imports.size(); ++i) {
        const auto spec = facts.str(facts.imports.spec[i]);
        const auto statement = facts.imports.range[i].bytes;
        if (statement.begin < span.begin || statement.end > span.end ||
            !spec.ends_with(std::string("::") + std::string(name))) {
            continue;
        }
        bool nested = false;
        for (std::size_t d = 0; d < facts.defs.size(); ++d) {
            const auto inner = facts.defs.range[d].bytes;
            if (d != owner.def && inner.begin > span.begin && inner.end <= span.end &&
                inner.begin <= statement.begin && inner.end >= statement.end) {
                nested = true;
                break;
            }
        }
        if (nested) {
            continue;
        }
        if (std::ranges::all_of(found, [&](SymRef target) {
                const auto& target_facts = rec(target.file).surface();
                const auto qualified =
                    target_facts.str(target_facts.defs.qualified_name[target.def]);
                return qualified == spec ||
                       (qualified.size() > spec.size() && qualified.ends_with(spec) &&
                        qualified.substr(qualified.size() - spec.size() - 2, 2) == "::");
            })) {
            return true;
        }
    }
    return false;
}

bool nested_in_body(const extract::FileFacts& facts, std::uint32_t def) {
    for (auto p = facts.defs.parent[def]; p != extract::kNone; p = facts.defs.parent[p]) {
        const auto k = facts.defs.kind[p];
        if (k == extract::DefKind::function || k == extract::DefKind::method) {
            return true;
        }
    }
    return false;
}

void QualifiedNames::add(FileId file, const FileRecord& record) {
    if (!record.surface().package.empty()) {
        packages_[record.package].push_back(file);
    }
    for (std::uint32_t d = 0; d < record.def_name.size(); ++d) {
        const NameEntry e{.ref = {file, d},
                          .kind = record.surface().defs.kind[d],
                          .family = record.family,
                          .global = !nested_in_body(record.surface(), d),
                          .file_local =
                              record.surface().defs.visibility[d] == extract::Visibility::file};
        names_[record.def_name[d]].push_back(e);
        qnames_[record.def_qname[d]].push_back(e);
    }
}

void QualifiedNames::remove(FileId file, const FileRecord& record) {
    if (!record.surface().package.empty()) {
        const auto it = packages_.find(record.package);
        std::erase(it->second, file);
        if (it->second.empty()) {
            packages_.erase(it);
        }
    }
    for (std::uint32_t d = 0; d < record.def_name.size(); ++d) {
        erase_file(names_, record.def_name[d], file);
        erase_file(qnames_, record.def_qname[d], file);
    }
}

std::span<const NameEntry> QualifiedNames::by_name(Sid name) const {
    return find(names_, name);
}

std::span<const NameEntry> QualifiedNames::by_qname(Sid qname) const {
    return find(qnames_, qname);
}

std::span<const FileId> QualifiedNames::in_package(Sid package) const {
    const auto it = packages_.find(package);
    return it == packages_.end() ? std::span<const FileId>{} : std::span<const FileId>(it->second);
}

} // namespace ulsp::analysis::resolve
