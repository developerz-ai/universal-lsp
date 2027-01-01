// The table of extensions (Extensions): what is in it of a file, and of a saved one, whose
// extensions are there under their names before anybody has read what they are written on.
#include "analysis/extract/csharp_type_identity.hpp"
#include "file_records.hpp"
#include "qualified_names.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

/// The bucket of `extensions` an extension written on `receiver` is in.
std::vector<SymRef>& bucket_of(StringPool& strings, Extensions& extensions,
                               std::string_view receiver) {
    return receiver.empty() ? extensions.any : extensions.by_receiver[strings.intern(receiver)];
}

bool is_extension(const FileRecord& record, std::uint32_t def) {
    return (record.surface().defs.modifiers[def] & extract::modifier::receiver) != 0 &&
           !record.is_confined(def); // else nobody outside means it
}

/// The classes a file's extensions are written on, as those classes are called: `import
/// p.Store as S` then `fun S.m()` is an extension of the one called Store. What the imports
/// bind is read at the first extension that asks.
class ExtensionReceivers {
public:
    explicit ExtensionReceivers(const extract::FileFacts& facts) : facts_(&facts) {}

    /// The last name; empty when no one name spells the class (Defs::receiver).
    std::string of(std::uint32_t def) {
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
                return leaf(spelled, facts_->language);
            }
        }
    }

private:
    static std::string leaf(std::string_view written, std::string_view language) {
        if (language == "csharp") {
            const auto key = extract::csharp_unqualified(extract::csharp_written(written));
            return std::string(extract::csharp_leaf(key));
        }
        return std::string(written.substr(written.find_last_of(".:") + 1));
    }

    /// (bound name, namespace it is bound in) -> the last name of what it is bound to.
    using Called = std::map<std::pair<std::string_view, std::uint32_t>, std::string>;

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
            const auto last = leaf(spec, facts.language);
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

} // namespace

void QualifiedNames::add_extensions(FileId file, const FileRecord& record) {
    ExtensionReceivers receivers(record.surface());
    for (std::uint32_t d = 0; d < record.def_name.size(); ++d) {
        if (is_extension(record, d)) {
            bucket_of(strings_, extensions_[family_key(record.family, record.def_name[d])],
                      receivers.of(d))
                .push_back({file, d});
        }
    }
}

void QualifiedNames::erase_extensions(FileId file, const FileRecord& record) {
    ExtensionReceivers receivers(record.surface());
    const auto of_file = [file](SymRef r) { return r.file == file; };
    std::set<std::pair<Sid, std::string>> erased;
    for (std::uint32_t d = 0; d < record.def_name.size(); ++d) {
        if (!is_extension(record, d)) {
            continue;
        }
        const auto receiver = receivers.of(d);
        const auto it = extensions_.find(family_key(record.family, record.def_name[d]));
        if (it == extensions_.end() || !erased.emplace(record.def_name[d], receiver).second) {
            continue;
        }
        auto& ext = it->second;
        std::erase_if(ext.unread, of_file);
        std::erase_if(bucket_of(strings_, ext, receiver), of_file);
        if (const auto b = receiver.empty() ? ext.by_receiver.end()
                                            : ext.by_receiver.find(strings_.intern(receiver));
            b != ext.by_receiver.end() && b->second.empty()) {
            ext.by_receiver.erase(b);
        }
        if (ext.by_receiver.empty() && ext.any.empty() && ext.unread.empty()) {
            extensions_.erase(it);
        }
    }
}

const Extensions* QualifiedNames::extensions(Sid family, Sid name, FileRecords& records) {
    reads.note(name, "extensions");
    bring_name(name);
    const auto it = extensions_.find(family_key(family, name));
    if (it == extensions_.end()) {
        return nullptr;
    }
    auto& found = it->second;
    const auto unread = std::exchange(found.unread, {});
    for (auto next = unread.begin(); next != unread.end();) {
        const auto file = next->file; // they come by file, whose imports are read once
        ExtensionReceivers receivers(records[file].surface());
        for (; next != unread.end() && next->file == file; ++next) {
            bucket_of(strings_, found, receivers.of(next->def)).push_back(*next);
        }
    }
    return &found;
}

} // namespace ulsp::analysis::resolve
