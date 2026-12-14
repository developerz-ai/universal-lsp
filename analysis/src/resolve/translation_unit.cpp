#include "translation_unit.hpp"

#include "engine/core/error.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using Mark = std::pair<std::uint32_t, std::uint32_t>;

bool in_conditional(const extract::FileFacts& facts, extract::Span at) {
    return std::ranges::any_of(facts.cpp->conditionals, [&](extract::Span region) {
        return region.begin <= at.begin && at.end <= region.end;
    });
}

} // namespace

TranslationUnit::TranslationUnit(const Workspace& ws, FileId root) {
    struct Frame {
        FileId file;
        std::uint32_t visit;
        std::size_t import = 0;
        std::size_t target = 0;
        Conditional conditional;
        std::vector<Mark> marks;
    };

    std::uint32_t segment = 0;
    std::vector<Frame> open;
    // Whether that is a new way to get there.
    const auto reach = [&](Entry& entry, Conditional how) {
        if (how == Conditional{}) {
            return std::exchange(entry.certain, std::min(entry.certain, segment)) == extract::kNone;
        }
        if (std::ranges::find(entry.conditional, how) != entry.conditional.end()) {
            return false;
        }
        entry.conditional.push_back(how);
        entry.since.push_back(segment);
        return true;
    };
    // A file read once before, maybe: what it includes is read now if not then.
    const auto reach_through = [&](FileId file, Conditional how) {
        std::vector<std::pair<FileId, Conditional>> pending{{file, how}};
        while (!pending.empty()) {
            const auto [from, outer] = pending.back();
            pending.pop_back();
            const auto& record = ws.records[from];
            const auto& facts = record.surface();
            for (std::size_t i = 0; i < record.imports.size(); ++i) {
                auto inner = outer;
                inner.nested = inner.nested || in_conditional(facts, facts.imports.range[i].bytes);
                for (const auto target : record.imports[i].targets) {
                    const auto entry = entries_.find(target);
                    if (entry != entries_.end() && reach(entry->second, inner)) {
                        pending.emplace_back(target, inner);
                    }
                }
            }
        }
    };
    const auto enter = [&](FileId file, Conditional conditional) {
        const auto visit = static_cast<std::uint32_t>(visits_.size());
        visits_.emplace_back();
        auto [entry, fresh] = entries_.try_emplace(file);
        entry->second.visits.push_back(visit);
        reach(entry->second, conditional);
        if (fresh) {
            files_.push_back(file);
        }
        open.push_back(
            {.file = file, .visit = visit, .conditional = conditional, .marks = {{0, segment++}}});
    };
    enter(root, {});
    while (!open.empty()) {
        auto& frame = open.back();
        const auto& record = ws.records[frame.file];
        const auto& facts = record.surface();
        if (frame.import >= record.imports.size()) {
            visits_[frame.visit] = {static_cast<std::uint32_t>(marks_.size()),
                                    static_cast<std::uint32_t>(frame.marks.size())};
            marks_.insert(marks_.end(), frame.marks.begin(), frame.marks.end());
            open.pop_back();
            continue;
        }
        const auto& targets = record.imports[frame.import].targets;
        const auto line = facts.imports.range[frame.import].bytes;
        if (frame.target >= targets.size()) {
            if (!targets.empty()) {
                frame.marks.emplace_back(line.end, segment++);
            }
            ++frame.import;
            frame.target = 0;
            continue;
        }
        const auto target = targets[frame.target++];
        if (target >= ws.records.size() || !ws.records[target].live) {
            continue;
        }
        auto conditional = frame.conditional;
        if (in_conditional(facts, line)) {
            if (frame.file == root && open.size() == 1) {
                conditional.root_line = line.begin;
            } else {
                conditional.nested = true;
            }
        }
        const auto& included = ws.records[target].surface();
        if (const auto seen = entries_.find(target); seen != entries_.end()) {
            const bool anew = reach(seen->second, conditional);
            if (std::ranges::any_of(open, [&](const Frame& f) { return f.file == target; })) {
                continue;
            }
            if (included.cpp->include_once) {
                if (anew) {
                    reach_through(target, conditional);
                }
                continue;
            }
        }
        if (visits_.size() >= kMaxInclusions) {
            complete_ = false;
            continue;
        }
        enter(target, conditional); // invalidates `frame`
    }
}

std::span<const TranslationUnit::Conditional> TranslationUnit::conditional(FileId file,
                                                                           TuPoint limit) const {
    const auto found = entries_.find(file);
    if (found == entries_.end() || found->second.certain <= limit.segment) {
        return {};
    }
    const auto& entry = found->second;
    const auto after = std::ranges::upper_bound(entry.since, limit.segment);
    return std::span(entry.conditional)
        .first(static_cast<std::size_t>(after - entry.since.begin()));
}

TuPoint TranslationUnit::at(const Visit& visit, std::uint32_t offset) const {
    const auto marks = std::span(marks_).subspan(visit.first_mark, visit.marks);
    const auto after = std::ranges::upper_bound(marks, offset, {}, &Mark::first);
    return {std::prev(after)->second, offset};
}

std::optional<TuPoint> TranslationUnit::first(FileId file, std::uint32_t offset) const {
    const auto entry = entries_.find(file);
    if (entry == entries_.end()) {
        return std::nullopt;
    }
    return at(visits_[entry->second.visits.front()], offset);
}

TuPoint TranslationUnit::first_in(FileId file, std::uint32_t offset) const {
    if (const auto point = first(file, offset)) {
        return *point;
    }
    throw core::InvariantError("resolve::TranslationUnit::first_in",
                               "file " + std::to_string(file) + " is not in the unit of file " +
                                   std::to_string(files_.front()),
                               "ask only for files() of this unit");
}

std::optional<TuPoint> TranslationUnit::last(FileId file, std::uint32_t offset,
                                             TuPoint limit) const {
    const auto entry = entries_.find(file);
    std::optional<TuPoint> best;
    if (entry != entries_.end()) {
        for (const auto v : entry->second.visits) {
            if (const auto point = at(visits_[v], offset);
                point <= limit && (!best || *best < point)) {
                best = point;
            }
        }
    }
    return best;
}

std::vector<TuPoint> TranslationUnit::reads(FileId file, std::uint32_t offset,
                                            TuPoint limit) const {
    std::vector<TuPoint> out;
    if (const auto entry = entries_.find(file); entry != entries_.end()) {
        for (const auto v : entry->second.visits) {
            if (const auto point = at(visits_[v], offset); point <= limit) {
                out.push_back(point);
            }
        }
    }
    return out;
}

TuPoint TranslationUnit::last_in(FileId file, std::uint32_t offset, TuPoint limit) const {
    if (const auto point = last(file, offset, limit)) {
        return *point;
    }
    throw core::InvariantError("resolve::TranslationUnit::last_in",
                               "offset " + std::to_string(offset) + " of file " +
                                   std::to_string(file) + " is not read before the limit",
                               "ask last() first whether the place, or one after it, is");
}

} // namespace ulsp::analysis::resolve
