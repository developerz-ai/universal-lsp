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

} // namespace ulsp::indexer
