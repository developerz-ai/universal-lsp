#include "index/file_refs.hpp"

#include "analysis/extract/type_hints.hpp"
#include "index/accessor_uses.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::RefContext;

std::vector<std::uint32_t> FileRefs::of_name(std::uint32_t file,
                                             std::span<const std::uint32_t> scopes,
                                             std::string_view name) {
    const Named& refs = named(file);
    std::vector<std::uint32_t> out;
    const auto add = [&](std::string_view written) {
        if (const auto imports = refs.imports.find(written); imports != refs.imports.end()) {
            out.insert(out.end(), imports->second.begin(), imports->second.end());
        }
        const auto places = refs.in.find(written);
        for (std::size_t i = 0; places != refs.in.end() && i < scopes.size(); ++i) {
            for (const Place& each :
                 std::ranges::equal_range(places->second, scopes[i], {}, &Place::scope)) {
                out.push_back(each.ref);
            }
        }
    };
    add(name);
    if (name.ends_with('=')) { // `total` in `till.total = 1` is of Ruby's `total=`
        add(name.substr(0, name.size() - 1));
    }
    std::ranges::sort(out);
    return out;
}

std::vector<std::uint32_t> FileRefs::of_symbol(std::uint32_t file, std::uint32_t scope,
                                               analysis::index::Row target) {
    std::vector<std::uint32_t> out;
    const auto add = [&](const Places& places) {
        for (const Place& each : std::ranges::equal_range(places, scope, {}, &Place::scope)) {
            out.push_back(each.ref);
        }
    };
    const auto add_of = [&](const ByName& names) {
        if (const auto places = names.find(snap_.symbols().name(target)); places != names.end()) {
            add(places->second);
        }
    };
    const Otherwise& refs = otherwise(file);
    if (may_use_accessors(snap_, snap_.files()[file]->language(), target)) {
        add(refs.all);
        return out;
    }
    add_of(named(file).in);
    add_of(refs.aliased);
    add(refs.running);
    std::ranges::sort(out);
    const auto again = std::ranges::unique(out);
    out.erase(again.begin(), again.end());
    return out;
}

const FileRefs::Named& FileRefs::named(std::uint32_t file) {
    const auto [known, fresh] = named_.try_emplace(file);
    Named& out = known->second;
    if (!fresh) {
        return out;
    }
    const auto& facts = snap_.files()[file]->extracted->facts();
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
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

const FileRefs::Otherwise& FileRefs::otherwise(std::uint32_t file) {
    const auto [known, fresh] = otherwise_.try_emplace(file);
    Otherwise& out = known->second;
    if (!fresh) {
        return out;
    }
    const auto& facts = snap_.files()[file]->extracted->facts();
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        if (facts.refs.context[i] == RefContext::import) {
            continue;
        }
        const Place place{facts.refs.enclosing[i], i};
        out.all.push_back(place);
        if (analysis::extract::runs_constructor(facts.str(facts.refs.receiver[i]))) {
            out.running.push_back(place);
        }
        for (const auto name : aliases_.of(file, facts, i)) {
            out.aliased[name].push_back(place);
        }
    }
    std::ranges::stable_sort(out.all, {}, &Place::scope);
    std::ranges::stable_sort(out.running, {}, &Place::scope);
    for (auto& [name, places] : out.aliased) {
        std::ranges::stable_sort(places, {}, &Place::scope);
    }
    return out;
}

} // namespace ulsp::indexer
