// What a workspace keeps of the places that scans asked about (engine/index/read_places.hpp).
// Parses are counted, never timed.
#include "analysis/extract/file_facts.hpp"
#include "engine/core/arena.hpp"
#include "engine/index/read_places.hpp"
#include "index/name_syntax.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <latch>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <vector>

namespace ulsp::test {
namespace {

using indexer::NamePlace;
using indexer::NameSyntax;
using indexer::ReadPlaces;

const analysis::parse::LanguageRegistry& registry() {
    return analysis::parse::LanguageRegistry::builtin();
}

/// A text of Python as an index has it.
struct Source {
    explicit Source(std::string code)
        : text(std::move(code)), language(*registry().find("python")),
          content(core::hash128(text)) {
        const core::ArenaScope scope;
        facts = analysis::extract::extract_file_facts(
                    language, text,
                    {.registry = &registry(), .stop = {}, .scratch = scope.resource(), .skip = {}})
                    .value();
    }

    NameSyntax syntax(ReadPlaces& places, const std::stop_token& stop = {}) const {
        return {places, path, language, registry(), text, content, facts, stop};
    }

    std::string path = "a.py";
    std::string text;
    const analysis::parse::Language& language;
    core::Hash128 content;
    analysis::extract::FileFacts facts;
};

/// `count` functions that each name `run` three times: a parameter, a member and a string.
std::string program(int count, const std::string& more = "") {
    std::string out = more;
    for (int i = 0; i < count; ++i) {
        out +=
            "def f" + std::to_string(i) + "(run, box):\n    box.run('run')\n    return run\n\n\n";
    }
    return out;
}

using Said = std::tuple<NamePlace::Kind, std::string, std::uint32_t>;

/// What the syntax says of each `run` in the text.
std::vector<Said> all_places(NameSyntax& syntax, std::string_view text) {
    std::vector<Said> out;
    for (auto at = text.find("run"); at != std::string_view::npos; at = text.find("run", at + 1)) {
        const auto begin = static_cast<std::uint32_t>(at);
        const NamePlace place = syntax.at(begin, begin + 3);
        out.emplace_back(place.kind, std::string(place.receiver), place.declared);
    }
    return out;
}

std::vector<Said> ask(ReadPlaces& places, const Source& source, const std::stop_token& stop = {}) {
    auto syntax = source.syntax(places, stop);
    return all_places(syntax, source.text);
}

TEST(ReadPlaces, WhatWasSaidOfAPlaceIsSaidAgainWithoutAParse) {
    ReadPlaces places;
    const Source source(program(3));
    const auto first = ask(places, source);
    ASSERT_EQ(first.size(), 12U);
    EXPECT_EQ(std::get<1>(first[1]), "box") << "a view of the text";
    EXPECT_EQ(places.parses(), 1U);
    // The same text at another address, as every request maps it.
    const Source copy(std::string(source.text));
    ASSERT_NE(copy.text.data(), source.text.data());
    auto syntax = copy.syntax(places);
    EXPECT_EQ(all_places(syntax, copy.text), first);
    const auto member = static_cast<std::uint32_t>(copy.text.find(".run") + 1);
    EXPECT_EQ(syntax.at(member, member + 3).receiver.data(), copy.text.data() + member - 4);
    EXPECT_EQ(places.parses(), 1U);
    // Another question of it, and another text, are read.
    EXPECT_FALSE(syntax.declares("absent"));
    EXPECT_EQ(places.parses(), 2U);
    EXPECT_FALSE(copy.syntax(places).declares("absent"));
    EXPECT_EQ(places.parses(), 2U);
    EXPECT_EQ(ask(places, Source(source.text + "\n")), first);
    EXPECT_EQ(places.parses(), 3U);
}

// Requests that ask about one name at once: one parses. ThreadSanitizer is run over this one.
TEST(ReadPlaces, ThoseWhoAskAtOnceShareOneParse) {
    constexpr std::size_t askers = 8;
    const Source source(program(300));
    for (int round = 0; round < 5; ++round) {
        ReadPlaces places;
        std::latch start(askers);
        std::array<std::vector<Said>, askers> got;
        {
            std::vector<std::jthread> threads;
            for (std::size_t i = 0; i < askers; ++i) {
                threads.emplace_back([&, i] {
                    start.arrive_and_wait();
                    got.at(i) = ask(places, source);
                });
            }
        }
        EXPECT_EQ(places.parses(), 1U);
        EXPECT_EQ(got.front().size(), 1200U);
        EXPECT_EQ(std::ranges::count(got, got.front()), static_cast<std::ptrdiff_t>(askers));
    }
}

// One of two requests is cancelled, wherever the parse for both of them is: the other one gets
// its whole answer, and nothing of what was read half way is kept.
TEST(ReadPlaces, ACancelledRequestSpoilsNoOtherOnes) {
    const Source source(program(300));
    ReadPlaces fresh;
    const auto want = ask(fresh, source);
    for (int round = 0; round < 10; ++round) {
        ReadPlaces places;
        std::stop_source stop;
        std::latch both(2);
        std::vector<Said> other;
        {
            const std::jthread first([&] {
                both.arrive_and_wait();
                (void)ask(places, source, stop.get_token());
            });
            const std::jthread second([&] {
                both.arrive_and_wait();
                other = ask(places, source);
            });
            stop.request_stop();
        }
        EXPECT_EQ(other, want);
        EXPECT_EQ(ask(places, source), want);
    }
}

TEST(ReadPlaces, WhatACancelledRequestReadIsNotKept) {
    ReadPlaces places;
    const Source source(program(3));
    std::stop_source stop;
    stop.request_stop();
    (void)ask(places, source, stop.get_token());
    auto syntax = source.syntax(places);
    EXPECT_FALSE(syntax.knows(static_cast<std::uint32_t>(source.text.find("run"))));
    ReadPlaces fresh;
    EXPECT_EQ(all_places(syntax, source.text), ask(fresh, source));
}

TEST(ReadPlaces, ThoseAskedAboutLeastRecentlyGoFirst) {
    constexpr std::size_t cap = std::size_t{64} << 10;
    ReadPlaces places(cap);
    const auto source = [](int i) {
        return Source(program(2, "x" + std::to_string(i) + " = 1\n"));
    };
    const Source asked_always = source(0);
    const Source asked_once = source(1);
    (void)ask(places, asked_once);
    for (int i = 2; i < 200; ++i) {
        (void)ask(places, asked_always);
        (void)ask(places, source(i));
        ASSERT_LE(places.bytes(), cap);
    }
    EXPECT_LT(places.size(), 150U) << "all of them fit: nothing had to go";
    EXPECT_EQ(places.parses(), 200U) << "the one asked about all the time was sent away";
    (void)ask(places, asked_once);
    EXPECT_EQ(places.parses(), 201U);
}

// Saved while a request reads the text from before: that one is answered to its end, and does
// not bring back what went.
TEST(ReadPlaces, WhatItsFileHoldsNoMoreGoesAndStaysGone) {
    ReadPlaces places;
    std::vector<Source> sources;
    for (int i = 0; i < 3; ++i) {
        sources.emplace_back(program(3, "x" + std::to_string(i) + " = 1\n"));
        sources.back().path = "f" + std::to_string(i) + ".py";
        (void)ask(places, sources.back());
    }
    const auto all = places.bytes();
    auto reading = sources[1].syntax(places);
    places.keep([&](std::string_view path, const core::Hash128& content) {
        EXPECT_EQ(content, sources.at(static_cast<std::size_t>(path[1] - '0')).content);
        return path != "f1.py";
    });
    EXPECT_EQ(places.size(), 2U);
    EXPECT_EQ(places.bytes() * 3, all * 2) << "three texts of one size";

    const auto parses = places.parses();
    EXPECT_EQ(all_places(reading, sources[1].text), ask(places, sources[0]));
    EXPECT_FALSE(reading.declares("absent"));
    EXPECT_EQ(places.size(), 2U);
    EXPECT_EQ(places.bytes() * 3, all * 2);
    EXPECT_EQ(places.parses(), parses + 1) << "for `absent`";
    places.keep([](std::string_view, const core::Hash128&) { return false; });
    EXPECT_EQ(places.size(), 0U);
    EXPECT_EQ(places.bytes(), 0U);
}

// The index goes on to new versions while requests ask. Run under ThreadSanitizer too.
TEST(ReadPlaces, TextsThatGoWhileOthersAskChangeNoAnswer) {
    ReadPlaces places;
    const Source source(program(40));
    ReadPlaces fresh;
    const auto want = ask(fresh, source);
    std::array<bool, 4> same{};
    {
        std::vector<std::jthread> asking;
        for (bool& mine : same) {
            asking.emplace_back([&] {
                mine = true;
                for (int i = 0; i < 20; ++i) {
                    mine = ask(places, source) == want && mine;
                }
            });
        }
        for (int i = 0; i < 200; ++i) {
            places.keep([&](std::string_view, const core::Hash128&) { return i % 2 == 0; });
        }
    }
    EXPECT_EQ(same, (std::array<bool, 4>{true, true, true, true}));
    places.keep([](std::string_view, const core::Hash128&) { return false; });
    EXPECT_EQ(places.bytes(), 0U);
}

// One text which exceeds its own allowance, even though there is room in the workspace cache.
// It is parsed once per request, as if nothing were kept, and the other texts stay.
TEST(ReadPlaces, ATextWithTooManyPlacesSendsNoOtherAway) {
    constexpr std::size_t cap = std::size_t{512} << 10;
    constexpr std::size_t count = 1'024;
    ReadPlaces places(cap);
    std::vector<Source> others;
    for (int i = 0; i < 50; ++i) {
        others.emplace_back(program(5, "x" + std::to_string(i) + " = 1\n"));
        (void)ask(places, others.back());
    }
    const auto before = places.bytes();
    ASSERT_EQ(places.size(), others.size());
    std::string text = "rows = [\n";
    for (std::size_t i = 0; i < count; ++i) {
        text += "run,\n";
    }
    const Source huge(text + "]\n");
    ReadPlaces ample;
    const auto first = ask(ample, huge);
    ASSERT_EQ(first.size(), count);
    const auto before_repeat = ample.parses();
    ASSERT_EQ(ask(ample, huge), first);
    ASSERT_EQ(ample.parses(), before_repeat) << "the control must retain all answers";
    ASSERT_GT(ample.bytes(), cap / ReadPlaces::one_text + 1024);
    ASSERT_LE(before + ample.bytes(), cap);

    for (int repeat = 0; repeat < 3; ++repeat) {
        SCOPED_TRACE(repeat);
        const auto parses = places.parses();
        EXPECT_EQ(ask(places, huge), first);
        EXPECT_EQ(places.parses(), parses + 1) << "once a request, not once a place";
        EXPECT_LE(places.bytes(), before + 1024);
    }
    const auto parses = places.parses();
    for (const Source& each : others) {
        (void)ask(places, each);
    }
    EXPECT_EQ(places.parses(), parses);
}

} // namespace
} // namespace ulsp::test
