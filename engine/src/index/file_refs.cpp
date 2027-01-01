#include "index/file_refs.hpp"

#include "analysis/extract/type_hints.hpp"
#include "index/accessor_uses.hpp"
#include "index/short_names.hpp"

#include <algorithm>
#include <iterator>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::RefContext;

/// Whether reference `i` gives something to a member: `till.total = 1` is of Ruby's `total=`.
static bool sets_member(const FileFacts& facts, std::uint32_t i) {
    return facts.refs.context[i] == RefContext::write && facts.refs.receiver[i].length != 0;
}

std::vector<std::uint32_t> FileRefs::of_name(std::uint32_t file,
                                             std::span<const std::uint32_t> scopes,
                                             std::string_view name) {
    const auto& facts = snap_.files()[file]->extracted->facts();
    const bool setter = name.ends_with('=');
    const auto set = name.substr(0, name.size() - (setter ? 1 : 0)); // `total` of `total=`
    Rows out;
    forget_if_full();
    if (!named_.contains(file) && once_.insert(file).second) {
        for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
            const auto written = facts.written(i);
            if ((written == name || (setter && written == set && sets_member(facts, i))) &&
                facts.refs.keyword_owner(i) == nullptr &&
                (facts.refs.context[i] == RefContext::import ||
                 std::ranges::binary_search(scopes, facts.refs.enclosing[i]))) {
                out.push_back(i);
            }
        }
        return out;
    }
    const Named& refs = named(file);
    const auto add = [&](std::string_view written, const auto& wanted) {
        if (const auto imports = refs.imports.find(written); imports != refs.imports.end()) {
            std::ranges::copy_if(imports->second, std::back_inserter(out), wanted);
        }
        const auto places = refs.in.find(written);
        for (std::size_t s = 0; places != refs.in.end() && s < scopes.size(); ++s) {
            for (const Place& each :
                 std::ranges::equal_range(places->second, scopes[s], {}, &Place::scope)) {
                if (wanted(each.ref)) {
                    out.push_back(each.ref);
                }
            }
        }
    };
    add(name, [](std::uint32_t) { return true; });
    if (setter) {
        add(set, [&](std::uint32_t i) { return sets_member(facts, i); });
    }
    std::ranges::sort(out);
    return out;
}

std::vector<std::uint32_t> FileRefs::of_symbol(std::uint32_t file, std::uint32_t scope,
                                               analysis::index::Row target) {
    forget_if_full();
    Rows out;
    const auto add = [&](const Places& places) {
        for (const Place& each : std::ranges::equal_range(places, scope, {}, &Place::scope)) {
            out.push_back(each.ref);
        }
    };
    const auto add_named = [&](std::string_view name) {
        const auto& names = named(file).in;
        if (const auto places = names.find(name); places != names.end()) {
            add(places->second);
        }
    };
    const Otherwise& refs = otherwise(file);
    if (may_use_accessors(snap_, snap_.files()[file]->language(), target)) {
        add(refs.all);
        return out;
    }
    const auto name = snap_.symbols().name(target);
    add_named(name);
    if (const auto brief = short_name(snap_, target); !brief.empty()) {
        add_named(brief);
    }
    add(refs.running);
    const Aliased& others = aliased(file, scope);
    if (const auto rows = others.find(name); rows != others.end()) {
        out.insert(out.end(), rows->second.begin(), rows->second.end());
    }
    std::ranges::sort(out);
    const auto again = std::ranges::unique(out);
    out.erase(again.begin(), again.end());
    return out;
}

void FileRefs::forget_if_full() {
    if (kept_ <= most_) {
        return;
    }
    once_.clear();
    named_.clear();
    otherwise_.clear();
    aliases_.forget();
    kept_ = 0;
}

const FileRefs::Named& FileRefs::named(std::uint32_t file) {
    const auto [known, fresh] = named_.try_emplace(file);
    Named& out = known->second;
    if (!fresh) {
        return out;
    }
    const auto& facts = snap_.files()[file]->extracted->facts();
    kept_ += facts.refs.size();
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        if (facts.refs.keyword_owner(i) != nullptr) {
            continue;
        }
        if (facts.refs.context[i] == RefContext::import) {
            out.imports[facts.written(i)].push_back(i);
        } else {
            out.in[facts.written(i)].push_back({facts.refs.enclosing[i], i});
        }
    }
    for (auto& [name, places] : out.in) {
        std::ranges::stable_sort(places, {}, &Place::scope);
    }
    return out;
}

FileRefs::Otherwise& FileRefs::otherwise(std::uint32_t file) {
    const auto [known, fresh] = otherwise_.try_emplace(file);
    Otherwise& out = known->second;
    if (!fresh) {
        return out;
    }
    const auto& facts = snap_.files()[file]->extracted->facts();
    kept_ += facts.refs.size();
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        if (facts.refs.context[i] == RefContext::import) {
            continue;
        }
        const Place place{facts.refs.enclosing[i], i};
        out.all.push_back(place);
        if (analysis::extract::runs_constructor(facts.str(facts.refs.receiver[i]))) {
            out.running.push_back(place);
        }
    }
    std::ranges::stable_sort(out.all, {}, &Place::scope);
    std::ranges::stable_sort(out.running, {}, &Place::scope);
    return out;
}

const FileRefs::Aliased& FileRefs::aliased(std::uint32_t file, std::uint32_t scope) {
    Otherwise& refs = otherwise(file);
    const auto [known, fresh] = refs.aliased.try_emplace(scope);
    if (fresh) {
        const auto& facts = snap_.files()[file]->extracted->facts();
        for (const Place& each : std::ranges::equal_range(refs.all, scope, {}, &Place::scope)) {
            for (const auto name : aliases_.of(file, facts, each.ref)) {
                known->second[name].push_back(each.ref);
            }
        }
    }
    return known->second;
}

} // namespace ulsp::indexer
