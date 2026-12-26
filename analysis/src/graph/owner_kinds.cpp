#include "analysis/graph/owner_kinds.hpp"

#include "analysis/extract/operator_names.hpp"
#include "engine/core/hash.hpp"

#include <algorithm>
#include <optional>
#include <string_view>

namespace ulsp::analysis::graph {
namespace {

using extract::DefKind;

std::optional<std::uint64_t> out_of_line_owner(const extract::FileFacts& facts, std::uint32_t def) {
    if (!OwnerKinds::has_owners(facts.language) || !extract::cpp_out_of_line(facts.defs, def)) {
        return std::nullopt;
    }
    const auto name = facts.str(facts.defs.qualified_name[def]);
    const auto cut = name.substr(0, extract::operator_in(name)).rfind("::");
    return cut == std::string_view::npos ? std::nullopt
                                         : std::optional(core::hash64(name.substr(0, cut)));
}

} // namespace

void OwnerKinds::replace(resolve::FileId file, const extract::FileFacts* facts) {
    if (const auto old = files_.find(file); old != files_.end()) {
        for (const auto key : old->second.namespaces) {
            --owners_[key].namespaces;
            touched_.insert(key);
        }
        for (const auto key : old->second.classes) {
            --owners_[key].classes;
            touched_.insert(key);
        }
        FlatSet<Key> owned;
        for (const auto& [def, key] : old->second.methods) {
            owned.insert(key);
        }
        for (const auto key : owned) { // once each, however many it has
            std::erase_if(owners_[key].methods, [&](resolve::SymRef m) { return m.file == file; });
            touched_.insert(key);
        }
        files_.erase(old);
    }
    if (facts == nullptr || !has_owners(facts->language)) {
        return;
    }
    auto& mine = files_[file];
    for (std::uint32_t d = 0; d < facts->defs.size(); ++d) {
        const auto kind = facts->defs.kind[d];
        if (const auto owner = out_of_line_owner(*facts, d)) {
            owners_[*owner].methods.push_back({file, d});
            mine.methods.emplace_back(d, *owner);
            touched_.insert(*owner);
            continue;
        }
        const bool space = kind == DefKind::module;
        if (!space && !extract::names_type(kind)) {
            continue;
        }
        const auto key = core::hash64(facts->str(facts->defs.qualified_name[d]));
        auto& owner = owners_[key];
        ++(space ? owner.namespaces : owner.classes);
        (space ? mine.namespaces : mine.classes).push_back(key);
        touched_.insert(key);
    }
}

bool OwnerKinds::free_function(const extract::FileFacts& facts, std::uint32_t def) const {
    const auto key = out_of_line_owner(facts, def);
    return key && is_namespace(*key);
}

bool OwnerKinds::free_function(resolve::SymRef method) const {
    const auto& methods = files_.at(method.file).methods;
    const auto row =
        std::ranges::lower_bound(methods, method.def, {}, &std::pair<std::uint32_t, Key>::first);
    return row != methods.end() && row->first == method.def && is_namespace(row->second);
}

bool OwnerKinds::is_namespace(Key key) const {
    const auto owner = owners_.find(key);
    return owner != owners_.end() && owner->second.namespaces != 0 && owner->second.classes == 0;
}

std::vector<resolve::SymRef> OwnerKinds::take_touched() {
    std::vector<resolve::SymRef> out;
    for (const auto key : touched_) {
        if (const auto it = owners_.find(key); it != owners_.end()) {
            out.insert(out.end(), it->second.methods.begin(), it->second.methods.end());
            if (it->second.methods.empty() && it->second.namespaces + it->second.classes == 0) {
                owners_.erase(it);
            }
        }
    }
    touched_.clear();
    std::ranges::sort(out, {}, [](resolve::SymRef r) { return std::pair{r.file, r.def}; });
    return out;
}

} // namespace ulsp::analysis::graph
