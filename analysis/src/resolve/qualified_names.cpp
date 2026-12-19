#include "qualified_names.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

using Names = FlatMap<Sid, NameEntries>;

std::span<const NameEntry> find(const Names& map, Sid key) {
    const auto it = map.find(key);
    return it == map.end() ? std::span<const NameEntry>{} : it->second.entries();
}

void add_entry(Names& map, Sid key, const NameEntry& entry) {
    const auto [it, inserted] = map.try_emplace(key, entry);
    if (!inserted) {
        it->second.add(entry);
    }
}

template <class Key>
void erase_refs(FlatMap<Key, std::vector<SymRef>>& map, Key key, FileId file) {
    if (const auto it = map.find(key); it != map.end()) {
        std::erase_if(it->second, [file](SymRef r) { return r.file == file; });
        if (it->second.empty()) {
            map.erase(it);
        }
    }
}

template <class Key>
std::span<const SymRef> refs_of(const FlatMap<Key, std::vector<SymRef>>& map, Key key) {
    const auto it = map.find(key);
    return it == map.end() ? std::span<const SymRef>{} : std::span<const SymRef>(it->second);
}

std::uint64_t family_key(Sid family, Sid name) {
    return (std::uint64_t{family} << 32U) | name;
}

void erase_file(Names& map, Sid key, FileId file) {
    const auto it = map.find(key);
    if (it != map.end() && it->second.erase_file(file)) {
        map.erase(it);
    }
}

} // namespace

void NameEntries::add(const NameEntry& entry) {
    if (!more_) {
        more_ = std::make_unique<std::vector<NameEntry>>(1, one_);
    }
    more_->push_back(entry);
}

bool NameEntries::erase_file(FileId file) {
    if (!more_) {
        return one_.ref.file == file;
    }
    std::erase_if(*more_, [file](const NameEntry& e) { return e.ref.file == file; });
    if (more_->size() > 1) {
        return false;
    }
    const bool none = more_->empty();
    if (!none) {
        one_ = more_->front();
    }
    more_.reset();
    return none;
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
    const auto entry = [&](std::uint32_t d) {
        return NameEntry{.ref = {file, d},
                         .kind = record.surface().defs.kind[d],
                         .global = !nested_in_body(record.surface(), d),
                         .file_local =
                             record.surface().defs.visibility[d] == extract::Visibility::file,
                         .family = record.family};
    };
    const auto& defs = record.surface().defs;
    for (std::uint32_t d = 0; d < record.def_name.size(); ++d) {
        add_entry(names_, record.def_name[d], entry(d));
        add_entry(qnames_, record.def_qname[d], entry(d));
        if (defs.kind[d] == extract::DefKind::constant && !nested_in_body(record.surface(), d)) {
            constants_[family_key(record.family, record.def_name[d])].push_back({file, d});
        }
        if ((defs.modifiers[d] & extract::modifier::receiver) != 0) {
            extensions_[record.def_name[d]].push_back({file, d});
        }
    }
    for (const auto& f : record.folded) {
        if (f.name != record.def_name[f.def]) {
            add_entry(names_, f.name, entry(f.def));
        }
        if (f.qname != record.def_qname[f.def]) {
            add_entry(qnames_, f.qname, entry(f.def));
        }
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
        erase_refs(constants_, family_key(record.family, record.def_name[d]), file);
        erase_refs(extensions_, record.def_name[d], file);
    }
    for (const auto& f : record.folded) {
        erase_file(names_, f.name, file);
        erase_file(qnames_, f.qname, file);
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

std::span<const SymRef> QualifiedNames::global_constants(Sid family, Sid name) const {
    return refs_of(constants_, family_key(family, name));
}

std::span<const SymRef> QualifiedNames::extensions(Sid name) const {
    return refs_of(extensions_, name);
}

std::span<const FileId> QualifiedNames::in_package(Sid package) const {
    const auto it = packages_.find(package);
    return it == packages_.end() ? std::span<const FileId>{} : std::span<const FileId>(it->second);
}

} // namespace ulsp::analysis::resolve
