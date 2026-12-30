#include "proven_refs.hpp"

#include <algorithm>
#include <ranges>
#include <span>
#include <tuple>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::kNone;
using extract::RefContext;
using graph::Provenance;

namespace {

/// What a certain edge is (indexer::certain), or the edges of a closed set (graph::means_one_of).
bool proves(const Outcome& o) {
    return (o.kind == Outcome::Kind::resolved &&
            (o.provenance == Provenance::resolved || o.provenance == Provenance::name_unique)) ||
           (o.kind == Outcome::Kind::candidates && o.closed);
}

constexpr auto by_place = [](SymRef at) { return std::pair(at.file, at.def); };

} // namespace

ProvenRefs::ProvenRefs(Workspace& ws, const extract::FileFacts& facts,
                       std::string_view attribute_suffix)
    : ws_(ws), facts_(facts), meant_(facts.refs.size()), attribute_suffix_(attribute_suffix) {
    const auto rows = std::views::iota(std::uint32_t{0}, static_cast<std::uint32_t>(meant_.size()));
    if (facts.language == "php" && std::ranges::any_of(rows, [&](std::uint32_t r) {
            return facts.written(r).size() != facts.refs.name[r].length;
        })) {
        for (const auto r : rows) {
            one_name_.try_emplace(facts.written(r), facts.refs.name[r].offset);
        }
    }
    if (attribute_suffix.empty()) {
        return;
    }
    FlatMap<std::string_view, std::uint32_t> brief;
    for (const auto r : rows) {
        if (facts.refs.context[r] == RefContext::decorate) {
            brief.try_emplace(facts.written(r), facts.refs.name[r].offset);
        }
    }
    for (std::uint32_t r = 0; r < meant_.size() && !brief.empty(); ++r) {
        const auto written = facts.written(r);
        if (!written.ends_with(attribute_suffix)) {
            continue;
        }
        const auto at = brief.find(written.substr(0, written.size() - attribute_suffix.size()));
        if (at != brief.end()) {
            one_name_.try_emplace(written, at->second);
        }
    }
}

std::string ProvenRefs::whole_name(std::uint32_t ref) const {
    return attribute_suffix_.empty() || facts_.refs.context[ref] != RefContext::decorate
               ? std::string()
               : std::string(facts_.written(ref)).append(attribute_suffix_);
}

std::uint64_t ProvenRefs::key(std::uint32_t ref) const {
    // A name is in the file's strings once (extract::FileFacts).
    const auto at = one_name_.find(facts_.written(ref));
    const auto name = at == one_name_.end() ? facts_.refs.name[ref].offset : at->second;
    return std::uint64_t{facts_.refs.enclosing[ref]} << 32U | name;
}

bool ProvenRefs::same(SymRef a, SymRef b) const {
    const bool sets = a.file == kNoFile && b.file == kNoFile && a.def != kNone && b.def != kNone;
    return a == b || (sets && sets_[a.def] == sets_[b.def]);
}

void ProvenRefs::add_to_group(std::uint32_t ref, Group& group) {
    meant_[ref].before = std::exchange(group.last, ref);
}

void ProvenRefs::add(std::uint32_t ref, const Outcome& o) {
    if (!proves(o)) {
        return;
    }
    SymRef to = o.targets.front();
    if (o.kind == Outcome::Kind::candidates) {
        auto all = o.targets;
        std::ranges::sort(all, {}, by_place);
        if (sets_.empty() || sets_.back() != all) {
            sets_.push_back(std::move(all));
        }
        to = {kNoFile, static_cast<std::uint32_t>(sets_.size() - 1)};
    }
    meant_[ref].to = to;
    Group& group = groups_[key(ref)];
    if (group.last == kNone || !same(meant_[group.last].to, to)) {
        group.apart = group.last != kNone;
        for (const SymRef each : o.targets) {
            note_unsaid(facts_.refs.enclosing[ref], facts_.written(ref), each);
        }
    }
    add_to_group(ref, group);
}

void ProvenRefs::add_unsaid(std::uint32_t from, const Outcome& o) {
    for (const SymRef to : proves(o) ? std::span<const SymRef>(o.targets) : std::span<SymRef>{}) {
        note_unsaid(from, {}, to);
    }
}

void ProvenRefs::note_unsaid(std::uint32_t scope, std::string_view written, SymRef to) {
    if (to.def == kNone) {
        return; // a file is not asked for by a name
    }
    const auto name = ws_.strings.str(ws_.records[to.file].def_name[to.def]);
    if (name != written) {
        unsaid_.push_back({name, scope, to});
    }
}

void ProvenRefs::join_unsaid() {
    if (unsaid_.empty()) {
        return;
    }
    const auto order = [](const Unsaid& u) {
        return std::tuple(u.name, u.scope, u.to.file, u.to.def);
    };
    std::ranges::sort(unsaid_, {}, order);
    const auto again = std::ranges::unique(unsaid_, {}, order);
    unsaid_.erase(again.begin(), again.end());
    std::uint64_t lengths = 0; // of their names, a bit each: most references have none of them
    for (const Unsaid& u : unsaid_) {
        lengths |= std::uint64_t{1} << (u.name.size() % 64);
    }
    const auto& refs = facts_.refs;
    const auto join = [&](std::uint32_t r, std::string_view name) {
        if ((lengths >> (name.size() % 64) & 1U) == 0) {
            return;
        }
        const auto here =
            std::ranges::equal_range(unsaid_, std::pair(name, refs.enclosing[r]), {},
                                     [](const Unsaid& u) { return std::pair(u.name, u.scope); });
        if (here.empty()) {
            return;
        }
        Group& group = groups_[key(r)];
        const bool one = group.last != kNone && !group.apart && here.size() == 1 &&
                         meant_[group.last].to == here.front().to;
        group.unsaid = group.unsaid || !one;
        group.apart = group.apart || !one;
    };
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        join(r, facts_.written(r));
        if (const auto whole = whole_name(r); !whole.empty()) {
            join(r, whole);
        }
    }
}

std::vector<ProvenRef> ProvenRefs::apart() {
    std::vector<ProvenRef> out;
    join_unsaid();
    if (groups_.empty()) {
        return out;
    }
    const auto& refs = facts_.refs;
    auto label = refs.keyword_labels.begin(); // names a parameter, which no edge does
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (label != refs.keyword_labels.end() && *label == r) {
            ++label;
            continue;
        }
        if (meant_[r].to != SymRef{} || refs.context[r] == RefContext::import) {
            continue;
        }
        if (const auto found = groups_.find(key(r)); found != groups_.end()) {
            found->second.apart = true;
            add_to_group(r, found->second);
        }
    }
    for (const auto& [name_in_scope, group] : groups_) {
        if (group.apart) {
            add_rows(group, out);
        }
    }
    std::ranges::sort(out, {}, [](const ProvenRef& row) {
        return std::tuple(row.reference, row.to.file, row.to.def);
    });
    return out;
}

void ProvenRefs::add_rows(const Group& group, std::vector<ProvenRef>& out) {
    std::vector<std::uint32_t> all;
    for (auto r = group.last; r != kNone; r = meant_[r].before) {
        all.push_back(r);
    }
    // One word may be two references, a call and a type: what one of them is proven to mean the
    // other does.
    const auto place = [&](std::uint32_t r) {
        const auto at = facts_.refs.range[r].bytes;
        return std::pair(at.begin, at.end);
    };
    std::ranges::sort(all, {}, [&](std::uint32_t r) {
        return std::tuple(place(r), meant_[r].to == SymRef{}, r);
    });
    for (std::size_t i = 1; i < all.size(); ++i) {
        SymRef& to = meant_[all[i]].to;
        to = to == SymRef{} && place(all[i]) == place(all[i - 1]) ? meant_[all[i - 1]].to : to;
    }
    const bool alike = !group.unsaid && std::ranges::all_of(all, [&](std::uint32_t r) {
        return same(meant_[r].to, meant_[all.front()].to);
    });
    const bool symbols = group.unsaid || std::ranges::any_of(all, [&](std::uint32_t r) {
                             return meant_[r].to.def != kNone; // else a module, which no name finds
                         });
    if (alike || !symbols) {
        return;
    }
    for (const auto r : all) {
        const SymRef to = meant_[r].to;
        if (to.file != kNoFile || to.def == kNone) {
            out.push_back({r, to});
            continue;
        }
        for (const SymRef each : sets_[to.def]) {
            out.push_back({r, each});
        }
    }
}

} // namespace ulsp::analysis::resolve
