#include "engine/render/affected.hpp"

#include "engine/core/count.hpp"
#include "engine/render/gone.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <tuple>
#include <utility>

namespace ulsp::render {
namespace {

using indexer::Doubt;
using indexer::DoubtKind;
using indexer::IndexSnapshot;

/// `function main (src/main.ts:5)`.
std::string place(const IndexSnapshot& snap, std::uint32_t node) {
    const auto v = indexer::view(snap, node);
    return v.kind + (v.name.empty() ? "" : " " + v.name) + " (" + v.path +
           (v.row ? ":" + std::to_string(v.line) : "") + ")";
}

std::string why(const IndexSnapshot& snap, const Doubt& doubt) {
    const std::string at = place(snap, doubt.node);
    std::string reaches =
        "the change " + std::string(proven(doubt) ? "reaches " : "may reach ") + at;
    if (const auto by = guessed(snap, doubt); !by.empty()) {
        reaches += " by a guessed use of `" + by + "`";
    }
    switch (doubt.kind) {
    case DoubtKind::unused_file:
        return "nothing indexed uses the changed " + at;
    case DoubtKind::entry_point:
        return reaches + ", which a request, a process or a framework may start";
    case DoubtKind::test_support:
        return reaches + ", which a test framework loads and no test names";
    case DoubtKind::unread_uses:
        return "more places spell the name of " + at + " than were read";
    }
    return "";
}

/// `a.py, b.py, c.py, ...`.
std::string some_of(const std::vector<std::string>& files) {
    constexpr std::size_t named = 3;
    std::string some;
    for (const auto& file : std::span(files).first(std::min(files.size(), named))) {
        some += (some.empty() ? "" : ", ") + file;
    }
    return some + (files.size() > named ? ", ..." : "");
}

} // namespace

bool proven(const Doubt& doubt) {
    return doubt.hops != indexer::kNoIndex;
}

std::string guessed(const IndexSnapshot& snap, const Doubt& doubt) {
    if (proven(doubt) || doubt.guessed == indexer::kNoIndex) {
        return {};
    }
    auto v = indexer::view(snap, doubt.guessed);
    return v.row ? std::move(v.name) : std::move(v.path);
}

/// First what was changed itself, then what it leads to: what is proven, the nearest of that, and
/// then what a guess leads to, which most of a program is.
std::string why_every_test(const IndexSnapshot& snap, const std::vector<std::string>& unknown,
                           const indexer::DiffSeeds& changed, const std::vector<Doubt>& doubts,
                           bool bounded) {
    const auto rank = [&](const Doubt& doubt) {
        const int kind = doubt.kind == DoubtKind::unused_file    ? 0
                         : doubt.kind == DoubtKind::entry_point  ? 1
                         : doubt.kind == DoubtKind::test_support ? 2
                                                                 : 3;
        // Of what the configuration bounds there is nothing to look at.
        return std::tuple(bounded && doubt.from_outside, kind == 3, !proven(doubt), kind,
                          doubt.hops);
    };
    const auto others =
        unknown.size() + changed.cut.size() + (changed.gone.whole() ? 0U : 1U) + doubts.size() - 1;
    const std::string more =
        others == 0 ? "" : " (and " + core::counted(others, "more reason") + ")";
    if (!unknown.empty()) {
        return unknown.front() + " is not indexed, so what depends on it is unknown" + more;
    }
    if (!changed.cut.empty()) {
        return "the diff is cut short at " + changed.cut.front() +
               ", so what else changed is unknown" + more;
    }
    if (!changed.gone.whole()) {
        return gone_unread(changed.gone) + more;
    }
    const Doubt& first = *std::ranges::min_element(doubts, {}, rank);
    return why(snap, first) + more +
           (first.from_outside && !bounded ? "; [affected] outside in ulsp.toml says which tests do"
                                           : "");
}

std::string most_tests(const indexer::AffectedTests& tests) {
    constexpr std::size_t many = 20; // fewer are run before anybody looks for a shorter list
    const auto listed = tests.files.size();
    if (tests.all || listed < many || 2 * listed <= tests.known || tests.sure.size() == listed) {
        return "";
    }
    return std::to_string(listed) + " of all " + std::to_string(tests.known) +
           " test files are selected";
}

std::string too_large(const indexer::AffectedTests& tests) {
    const auto& files = tests.too_large;
    if (files.empty()) {
        return {};
    }
    const bool one = files.size() == 1;
    const auto over = some_of(files) + (one ? " is" : " are") + " over the size limit of the index";
    if (tests.all) {
        return over + ": a test that is there is not listed";
    }
    return over + " and " + (one ? "writes" : "write") +
           " the name of something the change reaches: a test that is there, or behind it, is not "
           "listed";
}

std::string taken_whole(const std::vector<std::string>& files) {
    if (files.empty()) {
        return {};
    }
    const std::string head = "the lines of the diff are not those of ";
    if (files.size() == 1) {
        return head + files.front() +
               " as it is indexed: every definition of it is taken as changed";
    }
    return head + core::counted(files.size(), "file") + " as they are indexed (" + some_of(files) +
           "): every definition of them is taken as changed";
}

std::string cut_short(const std::vector<std::string>& files) {
    return files.empty() ? ""
                         : "the diff is cut short at " + some_of(files) +
                               ": lines that its headers call for are missing, and what came after "
                               "them is not judged";
}

} // namespace ulsp::render
