#include "qualified_names.hpp"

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
    for (const auto& [name, ref] : record.mixins) {
        included_[name].push_back({file, ref});
    }
}

std::span<const SymRef> QualifiedNames::included(Sid name) const {
    const auto it = included_.find(name);
    return it == included_.end() ? std::span<const SymRef>{} : std::span<const SymRef>(it->second);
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
    for (const auto& [name, ref] : record.mixins) {
        if (const auto it = included_.find(name); it != included_.end()) {
            std::erase_if(it->second, [file](SymRef r) { return r.file == file; });
            if (it->second.empty()) {
                included_.erase(it);
            }
        }
    }
}

std::span<const NameEntry> QualifiedNames::by_name(Sid name) const {
    return find(names_, name);
}

bool QualifiedNames::is_namespace(Sid qname) const {
    bool module = false;
    for (const auto& e : by_qname(qname)) {
        if (e.kind == extract::DefKind::class_ || e.kind == extract::DefKind::type ||
            e.kind == extract::DefKind::interface) {
            return false;
        }
        module = module || e.kind == extract::DefKind::module;
    }
    return module;
}

std::span<const NameEntry> QualifiedNames::by_qname(Sid qname) const {
    return find(qnames_, qname);
}

std::span<const FileId> QualifiedNames::in_package(Sid package) const {
    const auto it = packages_.find(package);
    return it == packages_.end() ? std::span<const FileId>{} : std::span<const FileId>(it->second);
}

} // namespace ulsp::analysis::resolve
