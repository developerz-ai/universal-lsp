// What is asked at each place of a name, or of each symbol of an answer, costs the same in a large
// file as in a small one, counted in steps (steps.hpp). Each of these went through the whole file,
// or the whole list, for every one of them.
#include "../index/index_fixture.hpp"
#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/use_lines.hpp"
#include "engine/index/whole_sets.hpp"
#include "index/named_programs.hpp"
#include "index/test_files.hpp"
#include "lsp/navigation.hpp"
#include "lsp/rename_refusals.hpp"
#include "mcp/tools/rename_otherwise.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

std::string repeated(int times, const std::string& text) {
    std::string out;
    for (int i = 0; i < times; ++i) {
        out += text;
    }
    return out;
}

class PlaceSteps : public IndexFixture {
protected:
    void load(int n, const std::vector<std::pair<std::string, std::string>>& files) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        index_ = open(options(scratch_.path() / ("cache" + std::to_string(n))));
        snap_ = index_->settle().snapshot;
    }

    std::uint32_t node(const std::string& spec) const {
        const auto rows = indexer::resolve_symbol(*snap_, spec);
        EXPECT_FALSE(rows.empty()) << spec;
        return rows.empty() ? 0 : snap_->row_node(rows.front());
    }

    /// The steps of asking what starts `programs`, and how many places each has.
    std::uint64_t steps_to_start(const std::vector<std::string>& programs, std::size_t places) {
        std::vector<std::uint32_t> files;
        for (const auto& path : programs) {
            files.push_back(snap_->file_index(path).value());
        }
        const auto root = repo();
        const indexer::TestFiles tests(*snap_);
        const indexer::NamedPrograms named(*snap_, root, tests);
        std::vector<indexer::NamedPrograms::Starts> starts;
        const auto taken = steps_of([&] { starts = named.starts_of(files, nullptr); });
        EXPECT_TRUE(std::ranges::all_of(
            starts, [&](const auto& each) { return each.places.size() == places && !each.open; }));
        return taken;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

// A bundle is one line, and `config` stands in it at every step.
TEST_F(PlaceSteps, AProgramsNameInALongLine) {
    const auto cost = [&](int words) {
        load(words, {{"tools/config.py", "#!/usr/bin/env python\n"},
                     {"web/app.js", repeated(words, "run(config );") + "\n"}});
        return steps_to_start({"tools/config.py"}, 0); // none is where a file's name can be
    };
    EXPECT_LE(growth(cost, 250), linear);
}

TEST_F(PlaceSteps, ProgramsCalledByTheirDirectories) {
    const auto cost = [&](int programs) {
        std::vector<std::pair<std::string, std::string>> files;
        std::vector<std::string> mains;
        for (int i = 0; i < programs; ++i) {
            const auto directory = "cmd/show" + std::to_string(i) + "/";
            mains.push_back(directory + "main.go");
            files.emplace_back(mains.back(), "package main\n\nfunc main() {}\n");
            files.emplace_back(directory + "run_test.go",
                               "package main\n\nfunc TestRun(t *testing.T) {}\n");
        }
        load(programs, files);
        return steps_to_start(mains, 1);
    };
    EXPECT_LE(growth(cost, 30), linear);
}

// One function that calls another a thousand times: whether it writes the name in one way.
TEST_F(PlaceSteps, TheLinesOfAProvenUse) {
    const auto cost = [&](int calls) {
        load(calls, {{"app/till.py", "def shut():\n    return 1\n\n\ndef evening():\n" +
                                         repeated(calls, "    shut()\n")}});
        const indexer::UseEdge edge{node("evening"), node("shut")};
        std::vector<indexer::UseLines> lines;
        const auto taken = steps_of(
            [&] { lines = indexer::use_lines(*snap_, std::span(&edge, 1), {.root = repo()}); });
        EXPECT_EQ(lines.front().lines.size(), static_cast<std::size_t>(calls));
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// Of a name whose uses in one function are not all proven the index keeps each, and is asked for
// each.
TEST_F(PlaceSteps, UsesOfOneFunctionThatAreNotAllProven) {
    const auto cost = [&](int calls) {
        load(calls, {{"app/till.py", "class Till:\n    def shut(self):\n        return 1\n\n\n"
                                     "def till() -> Till:\n    return Till()\n\n\n"
                                     "def evening(other):\n" +
                                         repeated(calls, "    till().shut()\n"
                                                         "    other.make().shut()\n")}});
        const indexer::UseEdge edge{node("evening"), node("Till.shut")};
        std::vector<indexer::ReferenceSite> sites;
        std::vector<indexer::UseLines> lines;
        const auto taken = steps_of([&] {
            sites = indexer::reference_sites(*snap_, edge.used);
            lines = indexer::use_lines(*snap_, std::span(&edge, 1), {.root = repo()});
        });
        EXPECT_EQ(std::ranges::count_if(sites, &indexer::ReferenceSite::certain), calls);
        EXPECT_EQ(lines.front().lines.size(), static_cast<std::size_t>(calls));
        EXPECT_EQ(lines.front().open.size(), static_cast<std::size_t>(calls));
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// `x.hub()` is a guess, whatever else its function may call: each user of a hub had every candidate
// of its other guesses gone through, to find out something of the proven ones alone.
TEST_F(PlaceSteps, TheOtherGuessesOfWhoeverGuesses) {
    constexpr int users = 40;
    const auto cost = [&](int classes) {
        std::string many;
        for (int i = 0; i < classes; ++i) {
            many +=
                "class M" + std::to_string(i) + ":\n    def many(self):\n        return 1\n\n\n";
        }
        std::string uses;
        for (int i = 0; i < users; ++i) {
            uses += "def c" + std::to_string(i) + "(x):\n    x.many()\n    return x.hub()\n\n\n";
        }
        load(classes, {{"hub.py", "class A:\n    def hub(self):\n        return 1\n\n\n"
                                  "class B:\n    def hub(self):\n        return 2\n"},
                       {"many.py", many},
                       {"uses.py", uses}});
        const auto hub = node("A.hub");
        auto sites = indexer::reference_sites(*snap_, hub); // which decodes the files
        const auto taken = steps_of([&] { sites = indexer::reference_sites(*snap_, hub); });
        EXPECT_EQ(sites.size(), static_cast<std::size_t>(users));
        EXPECT_TRUE(std::ranges::none_of(sites, &indexer::ReferenceSite::certain));
        return taken;
    };
    const auto few = cost(2);
    const auto many = cost(28); // a reference has 32 candidates at most
    EXPECT_GT(few, 0U);
    EXPECT_LE(many, few + few / 4);
}

// `Kind.tills` is the class's own, unless something in the file is assigned to `Kind`.
TEST_F(PlaceSteps, ATypeAskedByItsName) {
    const auto cost = [&](int uses) {
        load(uses, {{"app/kind.py", "class Kind:\n    tills = 1\n\n\n"
                                    "class Other:\n    tills = 2\n\n\ndef evening(x):\n" +
                                        repeated(uses, "    Kind.tills.shut()\n") +
                                        "    x.tills.shut()\n"}});
        const auto text = slurp(repo() / "app/kind.py");
        // As of a buffer that is not the file: nothing is asked of what the index proves.
        std::vector<indexer::SitePlace> places;
        for (const auto& site : indexer::reference_sites(*snap_, node("Kind.tills"))) {
            const auto at = indexer::identifier_in(text, {site.begin, site.end}, "tills");
            places.push_back({site.file, at.begin, false});
        }
        std::vector<indexer::SiteMeaning> meanings;
        const auto taken = steps_of([&] {
            meanings = indexer::site_meanings(*snap_, node("Kind.tills"), places, {.root = repo()});
        });
        EXPECT_EQ(std::ranges::count(meanings, indexer::SiteMeaning::subject), uses);
        return taken;
    };
    EXPECT_LE(growth(cost, 250), linear);
}

// A rename asks at each of its places whether the word there names something else too, and all
// references of the file were gone through for every one of them.
TEST_F(PlaceSteps, WhetherAWordNamesTwoThings) {
    const auto cost = [&](int calls) {
        const auto text = "class Till\n  delegate :total, to: :cart\n\n  def evening\n" +
                          repeated(calls, "    total()\n") + "  end\nend\n";
        load(calls, {{"app/till.rb", text}});
        lsp::detail::Symbol total;
        total.snap = snap_;
        total.name = "total";
        const auto file = snap_->file_index("app/till.rb").value();
        std::vector<indexer::SitePlace> places;
        for (auto at = text.find("total()"); at != std::string::npos;
             at = text.find("total()", at + 1)) {
            places.push_back({file, static_cast<std::uint32_t>(at)});
        }
        EXPECT_EQ(places.size(), static_cast<std::size_t>(calls));
        const auto taken =
            steps_of([&] { lsp::detail::refuse_shared_words(total, places, {.root = repo()}); });
        places.push_back({file, static_cast<std::uint32_t>(text.find("total"))});
        EXPECT_THROW(lsp::detail::refuse_shared_words(total, places, {.root = repo()}),
                     rpc::RpcError);
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// Nor does the rename tool go through them for each to know whether the word is another one, that a
// framework runs the method for: `delay` of Celery's `run`.
TEST_F(PlaceSteps, WhetherAWordRunsWhatIsRenamed) {
    const auto cost = [&](int calls) {
        const auto text = "class Resize:\n    def run(self):\n        return 1\n\n"
                          "    def evening(self):\n        Resize().delay()\n" +
                          repeated(calls, "        self.run()\n");
        load(calls, {{"app/tasks.py", text}});
        const auto file = snap_->file_index("app/tasks.py").value();
        std::vector<std::uint32_t> places{static_cast<std::uint32_t>(text.find("delay()"))};
        for (auto at = text.find("run()"); at != std::string::npos;
             at = text.find("run()", at + 1)) {
            places.push_back(static_cast<std::uint32_t>(at));
        }
        EXPECT_EQ(places.size(), static_cast<std::size_t>(calls) + 1);
        std::vector<std::uint32_t> another;
        const auto taken = steps_of([&] {
            const indexer::NameScan scan{.root = repo()};
            indexer::SharedWords shared(*snap_, scan);
            for (const auto place : places) {
                if (mcp::detail::spells_another(*snap_, shared, file, place, "run")) {
                    another.push_back(place);
                }
            }
        });
        EXPECT_EQ(another, std::vector{places.front()});
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// `api.shut()` may read what the file hands out, if `api` is that. The statements that would say
// so were gone through for each.
TEST_F(PlaceSteps, WhatAFileHandsOut) {
    const auto cost = [&](int calls) {
        load(calls, {{"src/till.js", "function shut() {}\nmodule.exports = { shut };\n" +
                                         repeated(calls, "api.shut();\n")}});
        indexer::HandedOut handed;
        const auto taken = steps_of([&] {
            handed =
                indexer::handed_out(*snap_, node("src/till.js:shut"), {}, true, {.root = repo()});
        });
        EXPECT_TRUE(handed.follows.empty() && handed.stays.empty());
        return taken;
    };
    EXPECT_LE(growth(cost, 60), linear);
}

// `impact` of a branch asks of all it changed which has no use proven by them together.
TEST_F(PlaceSteps, SymbolsAskedAboutTogether) {
    const auto cost = [&](int symbols) {
        std::string text;
        for (int i = 0; i < symbols; ++i) {
            const auto n = std::to_string(i);
            text += "def shut" + n + "():\n    return 1\n\n\nclass Till" + n +
                    ":\n    def shut(self):\n        return 1\n\n\n";
        }
        load(symbols, {{"app/till.py", text}});
        std::vector<std::uint32_t> nodes;
        for (const auto row : snap_->rows_of_file(0)) {
            nodes.push_back(snap_->row_node(row));
        }
        std::vector<std::uint32_t> unproven;
        const auto taken = steps_of([&] { unproven = indexer::unproven_together(*snap_, nodes); });
        EXPECT_EQ(unproven, nodes);
        EXPECT_EQ(nodes.size(), static_cast<std::size_t>(symbols) * 3);
        return taken;
    };
    EXPECT_LE(growth(cost, 60), linear);
}

} // namespace
} // namespace ulsp::test
