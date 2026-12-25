#include "qualified_names.hpp"

#include "analysis/resolve/family.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

using Names = ankerl::unordered_dense::segmented_map<Sid, NameEntries>;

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

std::span<const FileId> files_at(const FlatMap<std::uint64_t, std::vector<FileId>>& map,
                                 std::uint64_t key) {
    const auto it = map.find(key);
    return it == map.end() ? std::span<const FileId>{} : std::span<const FileId>(it->second);
}

/// The bucket of `extensions` an extension written on `receiver` is in.
std::vector<SymRef>& bucket_of(StringPool& strings, Extensions& extensions,
                               std::string_view receiver) {
    return receiver.empty() ? extensions.any : extensions.by_receiver[strings.intern(receiver)];
}

/// The classes a file's extensions are written on, as those classes are called: `import
/// p.Store as S` then `fun S.m()` is an extension of the one called Store. What the imports
/// bind is read at the first extension that asks.
class ExtensionReceivers {
public:
    explicit ExtensionReceivers(const extract::FileFacts& facts) : facts_(&facts) {}

    /// The last name; empty when no one name spells the class (Defs::receiver).
    std::string_view of(std::uint32_t def) {
        const auto spelled = facts_->receiver_of(def);
        if (spelled.empty()) {
            return {};
        }
        const auto& names = called();
        // An alias holds in the namespace it is written in; an inner one hides an outer.
        for (auto row = def;; row = facts_->defs.parent[row]) {
            if (const auto it = names.find({spelled, row}); it != names.end()) {
                return it->second;
            }
            if (row == extract::kNone) {
                return spelled;
            }
        }
    }

private:
    /// (bound name, namespace it is bound in) -> the last name of what it is bound to.
    using Called = std::map<std::pair<std::string_view, std::uint32_t>, std::string_view>;

    const Called& called() {
        if (!called_) {
            called_ = read(*facts_);
        }
        return *called_;
    }

    static Called read(const extract::FileFacts& facts) {
        Called out;
        const auto scopes = import_namespaces(facts);
        const auto& im = facts.imports;
        for (std::uint32_t i = 0; i < im.spec.size(); ++i) {
            const auto spec = facts.str(im.spec[i]);
            const auto last = spec.substr(spec.find_last_of(".:") + 1);
            for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
                // Of two in one namespace the last is meant, of two in none the first.
                const auto [at, first] =
                    out.try_emplace({facts.str(im.bound_names[k]), scopes[i]}, last);
                if (!first && scopes[i] != extract::kNone) {
                    at->second = last;
                }
            }
        }
        return out;
    }

    const extract::FileFacts* facts_;
    std::optional<Called> called_;
};

std::vector<Sid> distinct(std::vector<Sid> names) {
    std::ranges::sort(names);
    const auto again = std::ranges::unique(names);
    names.erase(again.begin(), again.end());
    return names;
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

std::vector<std::uint32_t> import_namespaces(const extract::FileFacts& facts) {
    // Both tables are in document order, and a namespace's range holds its own.
    std::vector<std::uint32_t> out(facts.imports.size(), extract::kNone);
    std::vector<std::uint32_t> open;
    std::uint32_t next = 0;
    for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
        const auto at = facts.imports.range[i].bytes.begin;
        for (; next < facts.defs.size() && facts.defs.range[next].bytes.begin <= at; ++next) {
            if (facts.defs.kind[next] == extract::DefKind::module) {
                open.push_back(next);
            }
        }
        while (!open.empty() && facts.defs.range[open.back()].bytes.end <= at) {
            open.pop_back();
        }
        out[i] = open.empty() ? extract::kNone : open.back();
    }
    return out;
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
        if (extract::callable(facts.defs.kind[p])) {
            return true;
        }
    }
    return false;
}

/// A method of a Go interface (QualifiedNames::interface_methods).
static bool asked_for(const FileRecord& record, std::uint32_t def) {
    const auto& defs = record.surface().defs;
    return record.language == "go" && defs.kind[def] == extract::DefKind::method &&
           defs.parent[def] != extract::kNone &&
           defs.kind[defs.parent[def]] == extract::DefKind::interface;
}

/// What a framework hands under which name of `record`'s definitions.
static std::vector<std::pair<Sid, std::uint32_t>> provided_names(const FileRecord& record) {
    std::vector<std::pair<Sid, std::uint32_t>> out;
    const auto& tests = record.surface().tests;
    for (std::uint32_t t = 0; t < tests.size(); ++t) {
        const auto def = tests.def[t];
        if (extract::provides(tests.kind[t]) && def != extract::kNone &&
            record.surface().str(tests.name[t]) ==
                record.surface().str(record.surface().defs.name[def])) {
            out.emplace_back(record.def_name[def], def);
        }
    }
    for (const auto& [def, name] : record.provided_as) {
        out.emplace_back(name, def);
    }
    return out;
}

static NameEntry entry_of(FileId file, const FileRecord& record, std::uint32_t def) {
    const auto& facts = record.surface();
    return {.ref = {file, def},
            .kind = facts.defs.kind[def],
            .global = !nested_in_body(facts, def),
            .file_local =
                facts.defs.visibility[def] == extract::Visibility::file ? Tri::yes : Tri::no,
            .among_snippets = !facts.snippets.empty(),
            .family = record.family};
}

NameEntry QualifiedNames::saved_entry(const Saved::Def& def) {
    return {.ref = def.ref,
            .kind = def.kind,
            .global = def.global,
            .file_local = Tri::maybe,
            .among_snippets = true,
            .family = strings_.intern(
                languages_.family(program_of(saved_->language(def.ref.file))))};
}

void QualifiedNames::bring_name(Sid name) {
    if (saved_ == nullptr || !brought_names_.insert(name).second) {
        return;
    }
    std::vector<Saved::Def> defs;
    saved_->add_named(strings_.str(name), defs);
    for (const auto& def : defs) {
        const auto entry = saved_entry(def);
        add_entry(names_, name, entry);
        if (def.kind == extract::DefKind::enum_member && def.global) {
            constants_[family_key(entry.family, name)].push_back(def.ref);
        }
    }
}

void QualifiedNames::bring_qname(Sid qname) {
    if (saved_ == nullptr || !brought_qnames_.insert(qname).second) {
        return;
    }
    std::vector<Saved::Def> defs;
    saved_->add_qualified(strings_.str(qname), defs);
    for (const auto& def : defs) {
        add_entry(qnames_, qname, saved_entry(def));
    }
}

void QualifiedNames::add(FileId file, const FileRecord& record) {
    for (std::uint32_t d = 0; d < record.def_name.size(); ++d) {
        if (record.is_confined(d)) {
            continue; // nobody outside means it
        }
        const auto entry = entry_of(file, record, d);
        bring_name(record.def_name[d]);
        bring_qname(record.def_qname[d]);
        add_entry(names_, record.def_name[d], entry);
        add_entry(qnames_, record.def_qname[d], entry);
        if (entry.kind == extract::DefKind::enum_member && entry.global) {
            constants_[family_key(record.family, record.def_name[d])].push_back({file, d});
        }
    }
    add_beside(file, record);
}

void QualifiedNames::add_beside(FileId file, const FileRecord& record) {
    if (!record.surface().package.empty()) {
        packages_[record.package].push_back(file);
    }
    if (record.file_class) {
        file_classes_[*record.file_class].push_back(file);
    }
    if (record.unseen_names == extract::UnseenNames::package) {
        ++sharing_[record.family][record.language];
    }
    const auto& defs = record.surface().defs;
    ExtensionReceivers receivers(record.surface());
    for (std::uint32_t d = 0; d < record.def_name.size(); ++d) {
        if (record.is_confined(d)) {
            continue; // nobody outside means it
        }
        if (asked_for(record, d)) {
            interface_methods_[family_key(record.family, record.def_name[d])].push_back({file, d});
        }
        if ((defs.modifiers[d] & extract::modifier::receiver) != 0) {
            bucket_of(strings_, extensions_[record.def_name[d]], receivers.of(d))
                .push_back({file, d});
        }
    }
    for (const auto& f : record.folded) {
        if (f.name != record.def_name[f.def]) {
            bring_name(f.name);
            add_entry(names_, f.name, entry_of(file, record, f.def));
        }
        if (f.qname != record.def_qname[f.def]) {
            bring_qname(f.qname);
            add_entry(qnames_, f.qname, entry_of(file, record, f.def));
        }
    }
    for (const auto& [name, def] : provided_names(record)) {
        providers_[family_key(record.family, name)].push_back({file, def});
    }
    for (const auto& [name, ref] : record.mixins) {
        included_[family_key(record.family, name)].push_back({file, ref});
    }
    for (const auto& [name, ref] : record.mixed_into) {
        mixed_into_[name].push_back({file, ref});
    }
    for (std::uint32_t i = 0; i < record.surface().imports.size(); ++i) {
        if (const auto spec = project_namespace(record.surface(), i); !spec.empty()) {
            project_usings_[family_key(record.family, strings_.intern(spec))].push_back(file);
        }
    }
}

std::span<const SymRef> QualifiedNames::interface_methods(Sid family, Sid name) const {
    const auto it = interface_methods_.find(family_key(family, name));
    return it == interface_methods_.end() ? std::span<const SymRef>{}
                                          : std::span<const SymRef>(it->second);
}

std::span<const SymRef> QualifiedNames::providers(Sid family, Sid name) const {
    return refs_of(providers_, family_key(family, name));
}

std::span<const Inclusion> QualifiedNames::included(Sid family, Sid name) const {
    const auto it = included_.find(family_key(family, name));
    return it == included_.end() ? std::span<const Inclusion>{}
                                 : std::span<const Inclusion>(it->second);
}

std::span<const Inclusion> QualifiedNames::mixed_into(Sid name) const {
    const auto it = mixed_into_.find(name);
    return it == mixed_into_.end() ? std::span<const Inclusion>{}
                                   : std::span<const Inclusion>(it->second);
}

void QualifiedNames::remove(FileId file, const FileRecord& record) {
    if (!record.surface().package.empty()) {
        const auto it = packages_.find(record.package);
        std::erase(it->second, file);
        if (it->second.empty()) {
            packages_.erase(it);
        }
    }
    if (record.file_class) {
        const auto it = file_classes_.find(*record.file_class);
        std::erase(it->second, file);
        if (it->second.empty()) {
            file_classes_.erase(it);
        }
    }
    if (record.unseen_names == extract::UnseenNames::package) {
        auto& languages = sharing_[record.family];
        if (const auto it = languages.find(record.language); --it->second == 0) {
            languages.erase(it);
        }
    }
    // Each name once, however often the file defines it: to erase one is to look at all that
    // the other files call so.
    for (const auto name : distinct(record.def_name)) {
        bring_name(name);
        erase_file(names_, name, file);
        erase_refs(constants_, family_key(record.family, name), file);
        erase_refs(interface_methods_, family_key(record.family, name), file);
    }
    for (const auto name : distinct(record.def_qname)) {
        bring_qname(name);
        erase_file(qnames_, name, file);
    }
    ExtensionReceivers receivers(record.surface());
    std::set<std::pair<Sid, std::string_view>> erased;
    for (std::uint32_t d = 0; d < record.def_name.size(); ++d) {
        if ((record.surface().defs.modifiers[d] & extract::modifier::receiver) == 0) {
            continue;
        }
        const auto receiver = receivers.of(d);
        const auto it = extensions_.find(record.def_name[d]);
        if (it == extensions_.end() || !erased.emplace(record.def_name[d], receiver).second) {
            continue;
        }
        auto& ext = it->second;
        std::erase_if(bucket_of(strings_, ext, receiver),
                      [file](SymRef r) { return r.file == file; });
        if (const auto b = receiver.empty() ? ext.by_receiver.end()
                                            : ext.by_receiver.find(strings_.intern(receiver));
            b != ext.by_receiver.end() && b->second.empty()) {
            ext.by_receiver.erase(b);
        }
        if (ext.by_receiver.empty() && ext.any.empty()) {
            extensions_.erase(it);
        }
    }
    for (const auto& f : record.folded) {
        erase_file(names_, f.name, file);
        erase_file(qnames_, f.qname, file);
    }
    for (const auto& [name, def] : provided_names(record)) {
        erase_refs(providers_, family_key(record.family, name), file);
    }
    const auto forget = [file](auto& all, auto key) {
        if (const auto it = all.find(key); it != all.end()) {
            std::erase_if(it->second, [file](const Inclusion& r) { return r.file == file; });
            if (it->second.empty()) {
                all.erase(it);
            }
        }
    };
    for (const auto& [name, ref] : record.mixins) {
        forget(included_, family_key(record.family, name));
    }
    for (const auto& [name, ref] : record.mixed_into) {
        forget(mixed_into_, name);
    }
    for (std::uint32_t i = 0; i < record.surface().imports.size(); ++i) {
        if (const auto spec = project_namespace(record.surface(), i); !spec.empty()) {
            const auto it = project_usings_.find(family_key(record.family, strings_.intern(spec)));
            if (it == project_usings_.end()) {
                continue;
            }
            if (const auto at = std::ranges::find(it->second, file); at != it->second.end()) {
                it->second.erase(at);
            }
            if (it->second.empty()) {
                project_usings_.erase(it);
            }
        }
    }
}

std::span<const NameEntry> QualifiedNames::by_name(Sid name) {
    bring_name(name);
    return find(names_, name);
}

bool QualifiedNames::is_namespace(Sid qname) {
    bool module = false;
    for (const auto& e : by_qname(qname)) {
        if (extract::names_type(e.kind)) {
            return false;
        }
        module = module || e.kind == extract::DefKind::module;
    }
    return module;
}

std::span<const FileId> QualifiedNames::project_usings(Sid family, Sid spec) const {
    return files_at(project_usings_, family_key(family, spec));
}

std::span<const NameEntry> QualifiedNames::by_qname(Sid qname) {
    bring_qname(qname);
    return find(qnames_, qname);
}

std::span<const SymRef> QualifiedNames::global_constants(Sid family, Sid name) {
    bring_name(name);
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

std::span<const FileId> QualifiedNames::file_class(Sid name) const {
    const auto it = file_classes_.find(name);
    return it == file_classes_.end() ? std::span<const FileId>{}
                                     : std::span<const FileId>(it->second);
}

bool QualifiedNames::mixed(Sid family) const {
    const auto it = sharing_.find(family);
    return it != sharing_.end() && it->second.size() > 1;
}

} // namespace ulsp::analysis::resolve
