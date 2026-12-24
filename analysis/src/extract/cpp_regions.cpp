#include "cpp_regions.hpp"

#include "cpp_macro_bodies.hpp"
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

/// `endif` of `#  endif // X`; empty for a line that is no directive.
std::string_view directive_word(std::string_view line) {
    line.remove_prefix(std::min(line.find_first_not_of(kBlank), line.size()));
    if (!line.starts_with('#')) {
        return {};
    }
    line.remove_prefix(std::min(line.find_first_not_of(kBlank, 1), line.size()));
    std::size_t end = 0;
    while (end < line.size() && line[end] >= 'a' && line[end] <= 'z') {
        ++end;
    }
    return line.substr(0, end);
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

/// From the name on, the `#define X` that is the next line that is not blank after an
/// `#ifndef X`; empty: there is none.
std::string_view own_define(std::string_view from) {
    const auto tested = after(from, "ifndef");
    const auto line = tested.find('\n');
    if (tested.empty() || line == std::string_view::npos) {
        return {};
    }
    const auto next = tested.find_first_not_of(" \t\r\n", line);
    if (next == std::string_view::npos) {
        return {};
    }
    const auto defined = after(tested.substr(next), "define");
    return first_word(defined) == first_word(tested) ? defined : std::string_view{};
}

bool guards_itself(std::string_view from) {
    return !own_define(from).empty();
}

/// `text` without the blanks and comments it starts with.
std::string_view without_comments(std::string_view text) {
    for (;;) {
        text.remove_prefix(std::min(text.find_first_not_of(" \t\r\n"), text.size()));
        const bool line = text.starts_with("//");
        if (!line && !text.starts_with("/*")) {
            return text;
        }
        const std::string_view end = line ? "\n" : "*/";
        const auto stop = text.find(end, 2);
        text.remove_prefix(stop == std::string_view::npos ? text.size() : stop + end.size());
    }
}

bool only_comments(std::string_view text) {
    return without_comments(text).empty();
}

/// `#define N 2`, and only comments between it and `end`: a default, and all there is.
bool lone_default(std::string_view define, const char* end) {
    const auto name = first_word(define).size();
    const auto body = directive_end(define, static_cast<std::uint32_t>(name));
    return !only_comments(define.substr(name, body - name)) &&
           only_comments({define.data() + body, end});
}

} // namespace

std::string_view include_guard(std::string_view source) {
    constexpr std::string_view mark = "\xEF\xBB\xBF";
    const auto text = without_comments(source.substr(source.starts_with(mark) ? mark.size() : 0));
    if (!guards_itself(text)) {
        return {};
    }
    const auto guard = first_word(after(text, "ifndef"));
    int depth = 0;
    for (std::size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find('\n', at), text.size() - 1) + 1;
        const auto word = directive_word(text.substr(at, end - at));
        depth += word.starts_with("if") ? 1 : 0;
        depth -= word == "endif" ? 1 : 0;
        if (word == "endif" && depth == 0) {
            // `#define N 2` was a default, no guard, when there is more after it or
            // nothing for it to guard.
            return only_comments(text.substr(end)) &&
                           !lone_default(own_define(text), text.data() + at)
                       ? guard
                       : std::string_view{};
        }
        at = end;
    }
    return guard; // its `#endif` is not written yet
}

void CppRegions::open(std::uint32_t at, std::string_view source, bool in_body) {
    if (branches_.empty() && only_comments(source.substr(0, at)) &&
        guards_itself(source.substr(at))) {
        guard_ = first_word(after(source.substr(at), "ifndef"));
    }
    const auto text = source.substr(at);
    enter(
        {{at, kNone},
         condition(text, 0),
         !in_body && guards_itself(text) && !defined_.contains(first_word(after(text, "ifndef")))});
}

void CppRegions::enter(Branch branch) {
    ++holding_[branch.condition];
    guards_ += branch.guard ? 1 : 0;
    open_.push_back(branches_.size());
    branches_.push_back(branch);
}

void CppRegions::leave(std::uint32_t at) {
    auto& branch = branches_[open_.back()];
    branch.span.end = at;
    guards_ -= branch.guard ? 1 : 0;
    --holding_[branch.condition];
    open_.pop_back();
}

bool CppRegions::unless_defined(std::string_view name) const {
    return std::ranges::any_of(cpp_unless_defined(name), [&](std::uint32_t spelled) {
        const auto open = holding_.find(spelled);
        return open != holding_.end() && open->second != 0;
    });
}

void CppRegions::next(std::uint32_t at, std::string_view source) {
    if (open_.empty()) {
        return;
    }
    const auto row = open_.back();
    leave(at);
    branches_[row].guard = false; // it has an alternative
    enter({{at, kNone}, condition(source.substr(at), branches_[row].condition), false});
}

void CppRegions::close(std::uint32_t at) {
    if (!open_.empty()) {
        leave(at);
    }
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

namespace ulsp::analysis::extract {

std::array<std::uint32_t, 3> cpp_unless_defined(std::string_view name) {
    const std::string x(name);
    return {detail::condition("#ifndef" + x, 0), detail::condition("#if!defined(" + x + ")", 0),
            detail::condition("#if!defined" + x, 0)};
}

} // namespace ulsp::analysis::extract
