#include "analysis/extract/python_arms.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <set>

namespace ulsp::analysis::extract {

bool is_arm(std::string_view label) noexcept {
    return label == kIfArm || label == kElseArm || label == kTryArm || label == kExceptArm;
}

PythonArms::PythonArms(const FileFacts& facts) {
    const auto& literals = facts.literals;
    std::uint32_t statements = 0;
    auto open = kNone; // the innermost around the one that is read
    for (std::size_t k = 0; k < literals.size(); ++k) {
        const auto label = facts.str(literals.label[k]);
        if (!is_arm(label)) {
            continue;
        }
        const auto& range = literals.range[k];
        auto beside = kNone; // the last one before it in the same place
        while (open != kNone && !holds(open, range.bytes.begin)) {
            beside = open;
            open = arms_[open].around;
        }
        const bool first = label == kIfArm || label == kTryArm || beside == kNone;
        arms_.push_back({.span = range.bytes,
                         .column = range.start_col,
                         .statement = first ? statements++ : arms_[beside].statement,
                         .around = open,
                         .label = label});
        open = static_cast<std::uint32_t>(arms_.size() - 1);
    }
}

std::uint32_t PythonArms::inner(std::uint32_t at) const {
    const auto next =
        std::ranges::upper_bound(arms_, at, {}, [](const Arm& arm) { return arm.span.begin; });
    auto arm = static_cast<std::uint32_t>(next - arms_.begin()) - 1; // kNone before the first
    while (arm != kNone && !holds(arm, at)) {
        arm = arms_[arm].around;
    }
    return arm;
}

std::uint32_t PythonArms::parts(std::uint32_t at, std::uint32_t other) const {
    auto out = kNone;
    for (auto arm = inner(at); arm != kNone && !holds(arm, other); arm = arms_[arm].around) {
        out = arm;
    }
    return out;
}

bool PythonArms::tried(std::uint32_t at) const {
    auto arm = inner(at);
    while (arm != kNone && arms_[arm].label != kTryArm) {
        arm = arms_[arm].around;
    }
    return arm != kNone;
}

bool PythonArms::plain(const TopBinding& by) const {
    const auto arm = inner(by.begin);
    return by.end != 0 && by.end != kNone && by.column == (arm == kNone ? 0 : arms_[arm].column);
}

bool PythonArms::done_before(const TopBinding& by, std::uint32_t at) const {
    const auto its = inner(by.begin);
    const auto other = parts(at, by.begin);
    return its != kNone && its == parts(by.begin, at) && arms_[its].label == kTryArm &&
           other != kNone && arms_[other].label == kElseArm &&
           arms_[other].statement == arms_[its].statement;
}

std::uint32_t PythonArms::from(std::uint32_t at) const {
    const auto arm = inner(at);
    if (arm == kNone || tried(at)) {
        return arm == kNone ? kNone : at;
    }
    return arms_[arm].span.begin;
}

bool PythonArms::apart(std::uint32_t one, std::uint32_t other) const {
    const auto a = parts(one, other);
    const auto b = parts(other, one);
    // What stands in the `try` ran as far as it did before an `except` does.
    return a != kNone && b != kNone && arms_[a].statement == arms_[b].statement &&
           arms_[a].label != kTryArm && arms_[b].label != kTryArm;
}

void PythonArms::leave(std::vector<TopBinding>& all, std::uint32_t from) const {
    std::erase_if(all, [&](const TopBinding& by) { return apart(by.begin, from); });
    for (auto& by : all) {
        if (parts(by.begin, from) == kNone) {
            by.sure = plain(by) && (!tried(by.begin) || by.end <= from);
        } else if (done_before(by, from)) {
            by.sure = plain(by);
        } // else it is as unsure as from anywhere
    }
}

std::string PythonArms::words(std::span<const TopBinding> all, std::span<const std::uint32_t> from,
                              std::span<const std::string> by) const {
    std::map<std::uint32_t, std::size_t> arms; // by their own order, those that bind it
    std::map<std::uint32_t, std::size_t> statements;
    std::string out;
    for (const auto& each : all) {
        out += plain(each) ? '!' : '?';
        for (auto arm = inner(each.begin); arm != kNone; arm = arms_[arm].around) {
            const auto its = arms.try_emplace(arm, arms.size()).first->second;
            const auto of = statements.try_emplace(arms_[arm].statement, statements.size());
            out += std::string(arms_[arm].label) + std::to_string(its) + '.' +
                   std::to_string(of.first->second);
        }
    }
    std::set<std::string> read;
    for (std::size_t i = 0; i < from.size(); ++i) {
        std::string where;
        for (auto arm = inner(from[i]); arm != kNone; arm = arms_[arm].around) {
            if (const auto of = statements.find(arms_[arm].statement); of != statements.end()) {
                const auto its = arms.find(arm);
                where += std::string(arms_[arm].label) + std::to_string(of->second) + '.' +
                         (its == arms.end() ? "" : std::to_string(its->second));
            }
        }
        if (!where.empty()) {
            const auto above = std::ranges::count_if(
                all, [&](const TopBinding& each) { return each.end <= from[i]; });
            read.insert(where + ' ' + std::to_string(above) + by[i]);
        }
    }
    for (const auto& each : read) {
        out += '\x1b' + each;
    }
    return out;
}

} // namespace ulsp::analysis::extract
