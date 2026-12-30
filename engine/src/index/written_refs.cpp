#include "engine/index/written_refs.hpp"

#include <algorithm>
#include <iterator>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::RefContext;

namespace {

/// Whether reference `i` is written `name`: `total` in `till.total = 1` is of Ruby's `total=`.
bool spells(const FileFacts& facts, std::uint32_t i, std::string_view name) {
    const auto written = facts.written(i);
    return written == name ||
           (facts.refs.context[i] == RefContext::write && facts.refs.receiver[i].length != 0 &&
            name.size() == written.size() + 1 && name.ends_with('=') && name.starts_with(written));
}

} // namespace

std::vector<std::uint32_t> WrittenRefs::of(std::uint32_t file, std::string_view name) {
    const auto& facts = snap_.files()[file]->extracted->facts();
    const auto size = static_cast<std::uint32_t>(facts.refs.size());
    const auto wanted = [&](std::uint32_t i) {
        return spells(facts, i, name) && facts.refs.keyword_owner(i) == nullptr;
    };
    Rows out;
    auto known = files_.find(file);
    if (known == files_.end() && once_.insert(file).second) {
        for (std::uint32_t i = 0; i < size; ++i) {
            if (wanted(i)) {
                out.push_back(i);
            }
        }
        return out;
    }
    if (known == files_.end()) {
        if (kept_ > most_kept) {
            files_.clear();
            once_.clear();
            scopes_.clear();
            kept_ = 0;
        }
        known = files_.try_emplace(file).first;
        for (std::uint32_t i = 0; i < size; ++i) {
            known->second[facts.written(i)].push_back(i);
        }
        kept_ += size;
    }
    const ByName& names = known->second;
    const auto add = [&](std::string_view written) {
        if (const auto at = names.find(written); at != names.end()) {
            std::ranges::copy_if(at->second, std::back_inserter(out), wanted);
        }
    };
    add(name);
    if (name.ends_with('=')) {
        const auto before = std::ssize(out);
        add(name.substr(0, name.size() - 1));
        std::ranges::inplace_merge(out, out.begin() + before);
    }
    return out;
}

std::vector<std::uint32_t> WrittenRefs::of(std::uint32_t file, std::string_view name,
                                           std::uint32_t scope) {
    std::pair key(file, std::string(name));
    auto known = scopes_.find(key);
    if (known == scopes_.end()) {
        const auto& refs = snap_.files()[file]->extracted->facts().refs;
        Scopes made;
        for (const auto i : of(file, name)) { // which may forget all the others
            (refs.context[i] == RefContext::import ? made.imports : made.rows[refs.enclosing[i]])
                .push_back(i);
        }
        known = scopes_.emplace(std::move(key), std::move(made)).first;
    }
    Rows out = known->second.imports;
    if (const auto its = known->second.rows.find(scope); its != known->second.rows.end()) {
        const auto imports = std::ssize(out);
        std::ranges::copy(its->second, std::back_inserter(out));
        std::ranges::inplace_merge(out, out.begin() + imports);
    }
    return out;
}

} // namespace ulsp::indexer
