#include "cpp_regions.hpp"

#include "engine/core/hash.hpp"

#include <algorithm>
#include <string>

namespace ulsp::analysis::extract::detail {
namespace {

constexpr std::string_view kBlank = " \t";

/// `rest` after `# <word> `, or nothing.
std::string_view after(std::string_view rest, std::string_view word) {
    if (!rest.starts_with('#')) {
        return {};
    }
    rest.remove_prefix(std::min(rest.find_first_not_of(kBlank, 1), rest.size()));
    if (!rest.starts_with(word)) {
        return {};
    }
    rest.remove_prefix(word.size());
    const auto name = rest.find_first_not_of(kBlank);
    return name == 0 || name == std::string_view::npos ? std::string_view{} : rest.substr(name);
}

std::string_view first_word(std::string_view text) {
    return text.substr(0, text.find_first_of(" \t\r\n/("));
}

/// The directive at the start of `from` without blanks and comments, a line
/// that goes on included; `before`: the hash of the branches it comes after.
std::uint32_t condition(std::string_view from, std::uint32_t before) {
    std::string spelled = std::to_string(before);
    for (std::size_t i = 0; i < from.size() && from[i] != '\n'; ++i) {
        const auto rest = from.substr(i);
        if (rest.starts_with("//")) {
            break;
        }
        if (rest.starts_with("/*")) {
            i = std::min(from.find("*/", i + 2), from.size() - 1) + 1;
        } else if (rest.starts_with("\\\n")) {
            ++i;
        } else if (rest.starts_with("\\\r\n")) {
            i += 2;
        } else if (kBlank.find(from[i]) == std::string_view::npos && from[i] != '\r') {
            spelled += from[i];
        }
    }
    return static_cast<std::uint32_t>(core::hash64(spelled));
}

/// `#ifndef X`, with `#define X` on the next line that is not blank.
bool guards_itself(std::string_view from) {
    const auto tested = after(from, "ifndef");
    const auto line = tested.find('\n');
    if (tested.empty() || line == std::string_view::npos) {
        return false;
    }
    const auto next = tested.find_first_not_of(" \t\r\n", line);
    if (next == std::string_view::npos) {
        return false;
    }
    const auto defined = after(tested.substr(next), "define");
    return !defined.empty() && first_word(defined) == first_word(tested);
}

bool only_comments(std::string_view text) {
    for (;;) {
        const auto at = text.find_first_not_of(" \t\r\n");
        if (at == std::string_view::npos) {
            return true;
        }
        text.remove_prefix(at);
        const std::string_view end = text.starts_with("//") ? "\n" : "*/";
        if (!text.starts_with("//") && !text.starts_with("/*")) {
            return false;
        }
        const auto stop = text.find(end, 2);
        if (stop == std::string_view::npos) {
            return true;
        }
        text.remove_prefix(stop + end.size());
    }
}

} // namespace

void CppRegions::open(std::uint32_t at, std::string_view source, bool in_body) {
    if (branches_.empty() && only_comments(source.substr(0, at)) &&
        guards_itself(source.substr(at))) {
        guard_ = first_word(after(source.substr(at), "ifndef"));
    }
    open_.push_back(branches_.size());
    const auto text = source.substr(at);
    branches_.push_back(
        {{at, kNone},
         condition(text, 0),
         !in_body && guards_itself(text) && !defined_.contains(first_word(after(text, "ifndef")))});
}

bool CppRegions::in_branch() const {
    return std::ranges::any_of(open_, [&](std::size_t row) { return !branches_[row].guard; });
}

void CppRegions::next(std::uint32_t at, std::string_view source) {
    if (open_.empty()) {
        return;
    }
    auto& before = branches_[open_.back()];
    before.span.end = at;
    before.guard = false; // it has an alternative
    const auto holds = condition(source.substr(at), before.condition);
    open_.back() = branches_.size();
    branches_.push_back({{at, kNone}, holds, false});
}

void CppRegions::close(std::uint32_t at) {
    if (open_.empty()) {
        return;
    }
    branches_[open_.back()].span.end = at;
    open_.pop_back();
}

bool CppRegions::read_once(std::string_view source) const {
    if (guard_.empty() || !branches_.front().guard || branches_.front().span.end == kNone) {
        return false;
    }
    auto rest = source.substr(branches_.front().span.end);
    rest.remove_prefix(std::min(rest.find("endif") + 5, rest.size()));
    return only_comments(rest);
}

void CppRegions::finish(CppFacts& facts, std::uint32_t end) const {
    for (const auto& branch : branches_) {
        if (!branch.guard) {
            facts.conditionals.push_back({branch.span.begin, std::min(branch.span.end, end)});
            facts.condition.push_back(branch.condition);
        }
    }
}

} // namespace ulsp::analysis::extract::detail
