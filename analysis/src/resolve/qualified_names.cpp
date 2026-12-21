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

bool encloses(const extract::FileFacts& facts, std::uint32_t outer, std::uint32_t inner) {
    for (auto row = inner; row != extract::kNone; row = facts.defs.parent[row]) {
        if (row == outer) {
            return true;
        }
    }
    return false;
}

/// The innermost namespace import `row` is written in (C# `namespace A { using T = X; }`);
/// kNone: the file's.
std::uint32_t written_in(const extract::FileFacts& facts, std::uint32_t row) {
    const auto at = facts.imports.range[row].bytes.begin;
    auto in = extract::kNone;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) { // in document order: inner last
        const auto span = facts.defs.range[d].bytes;
        if (facts.defs.kind[d] == extract::DefKind::module && span.begin <= at && at < span.end) {
            in = d;
        }
    }
    return in;
}

/// The last name of the class an extension is written on, as that class is called
/// (through an import's alias); empty when no one name spells it (Defs::receiver).
std::string_view extension_receiver(const extract::FileFacts& facts, std::uint32_t def) {
    const auto spelled = facts.receiver_of(def);
    if (spelled.empty()) {
        return {};
    }
    // `import p.Store as S` then `fun S.m()`: an extension of the class called Store.
    // An alias holds in the namespace it is written in; an inner one hides an outer.
    const auto& im = facts.imports;
    std::string_view found = spelled;
    auto found_in = extract::kNone;
    bool aliased = false;
    for (std::uint32_t i = 0; i < im.spec.size(); ++i) {
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            if (facts.str(im.bound_names[k]) != spelled) {
                continue;
            }
            const auto in = written_in(facts, i);
            if ((in == extract::kNone || encloses(facts, in, def)) &&
                (!aliased || (in != extract::kNone &&
                              (found_in == extract::kNone || encloses(facts, found_in, in))))) {
                const auto spec = facts.str(im.spec[i]);
                found = spec.substr(spec.find_last_of(".:") + 1);
                found_in = in;
                aliased = true;
            }
        }
    }
    return found;
}

/// The bucket of `extensions` the definition is in.
std::vector<SymRef>& bucket_of(StringPool& strings, Extensions& extensions,
                               const extract::FileFacts& facts, std::uint32_t def) {
    const auto receiver = extension_receiver(facts, def);
    return receiver.empty() ? extensions.any : extensions.by_receiver[strings.intern(receiver)];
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

std::string_view project_namespace(const extract::FileFacts& facts, std::uint32_t row) {
    // `global using E = Ext;` binds the name E: it brings no extension into scope.
    if (facts.imports.project_wide[row] == 0 || facts.imports.bound_count[row] != 0) {
        return {};
    }
    auto spec = facts.str(facts.imports.spec[row]);
    return spec.starts_with("global::") ? spec.substr(8) : spec;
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

void QualifiedNames::add(StringPool& strings, FileId file, const FileRecord& record) {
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
            bucket_of(strings, extensions_[record.def_name[d]], record.surface(), d)
                .push_back({file, d});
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
    for (std::uint32_t i = 0; i < record.surface().imports.size(); ++i) {
        if (const auto spec = project_namespace(record.surface(), i); !spec.empty()) {
            ++project_usings_[family_key(record.family, strings.intern(spec))];
        }
    }
}

std::span<const SymRef> QualifiedNames::included(Sid name) const {
    const auto it = included_.find(name);
    return it == included_.end() ? std::span<const SymRef>{} : std::span<const SymRef>(it->second);
}

void QualifiedNames::remove(StringPool& strings, FileId file, const FileRecord& record) {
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
        if (const auto it = extensions_.find(record.def_name[d]);
            it != extensions_.end() &&
            (record.surface().defs.modifiers[d] & extract::modifier::receiver) != 0) {
            auto& ext = it->second;
            const auto receiver = extension_receiver(record.surface(), d);
            std::erase_if(bucket_of(strings, ext, record.surface(), d),
                          [file](SymRef r) { return r.file == file; });
            if (const auto b = receiver.empty() ? ext.by_receiver.end()
                                                : ext.by_receiver.find(strings.intern(receiver));
                b != ext.by_receiver.end() && b->second.empty()) {
                ext.by_receiver.erase(b);
            }
            if (ext.by_receiver.empty() && ext.any.empty()) {
                extensions_.erase(it);
            }
        }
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
    for (std::uint32_t i = 0; i < record.surface().imports.size(); ++i) {
        if (const auto spec = project_namespace(record.surface(), i); !spec.empty()) {
            const auto it = project_usings_.find(family_key(record.family, strings.intern(spec)));
            if (it != project_usings_.end() && --it->second == 0) {
                project_usings_.erase(it);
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

bool QualifiedNames::project_using(Sid family, Sid spec) const {
    return project_usings_.contains(family_key(family, spec));
}

std::span<const NameEntry> QualifiedNames::by_qname(Sid qname) const {
    return find(qnames_, qname);
}

std::span<const SymRef> QualifiedNames::global_constants(Sid family, Sid name) const {
    return refs_of(constants_, family_key(family, name));
}

const Extensions* QualifiedNames::extensions(Sid name) const {
    const auto it = extensions_.find(name);
    return it == extensions_.end() ? nullptr : &it->second;
}

std::span<const FileId> QualifiedNames::in_package(Sid package) const {
    const auto it = packages_.find(package);
    return it == packages_.end() ? std::span<const FileId>{} : std::span<const FileId>(it->second);
}

} // namespace ulsp::analysis::resolve
