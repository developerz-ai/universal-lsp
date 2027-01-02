// The scan for a name goes through the files that write it once, counted in steps (steps.hpp).
// A module opened in every one of them is one symbol, not as many namesakes for each place.
#include "../../analysis/held_clock.hpp"
#include "../index/index_fixture.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "index/name_subject.hpp"
#include "index/name_verdict.hpp"
#include "index/workspace_words.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <ranges>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class NameSteps : public IndexFixture {
protected:
    /// Steps are counted, and counting is slow: a file must not run out of time for that.
    analysis::test::HeldClock held_;

    /// The steps of the scan for a Ruby `Shop` that each of `files` files opens. `from.Shop`
    /// is a value's member, which what else is called Shop decides.
    std::uint64_t steps_of_a_scan(int files) {
        fs::remove_all(repo());
        for (int i = 1; i <= files; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / "lib" / ("shop" + n + ".rb"),
                 "module Shop\n  def self.open" + n + "(from)\n    from.Shop\n  end\nend\n");
        }
        const auto index = open(options(scratch_.path() / ("cache" + std::to_string(files))));
        const auto snap = index->settle().snapshot;
        const auto rows = indexer::resolve_symbol(*snap, "lib/shop1.rb:Shop");
        EXPECT_EQ(rows.size(), 1U);
        if (rows.empty()) {
            return 0;
        }
        indexer::NameUses uses;
        const auto taken = steps_of([&] {
            uses = indexer::unexplained_uses(*snap, snap->row_node(rows.front()),
                                             {.root = repo(), .again = true});
        });
        EXPECT_TRUE(uses.complete);
        EXPECT_TRUE(uses.unexplained.empty());
        EXPECT_EQ(uses.again.size(), static_cast<std::size_t>(files) - 1);
        return taken;
    }
};

TEST_F(NameSteps, AModuleOpenedInManyFilesIsReadOnce) {
    EXPECT_LE(growth([&](int files) { return steps_of_a_scan(files); }, 60), linear);
}

// Each of 40 tests has a `setup`, and a page writes the word: whether that is in a script of the
// page was read back through the page for each of the 40, at each place.
TEST_F(NameSteps, APlaceInAPageIsReadOnceForAllOfAName) {
    const auto cost = [&](int classes) {
        fs::remove_all(repo());
        std::string code;
        for (int i = 0; i < classes; ++i) {
            code += "class Box" + std::to_string(i) + "\n  def setup\n    1\n  end\nend\n";
        }
        spit(repo() / "lib/boxes.rb", code);
        std::string page = "<html><body>\n<p>{{ box.setup }}</p>\n"; // so it is read
        for (int i = 0; i < 150; ++i) {
            page += "<p>run setup now</p>\n";
        }
        spit(repo() / "docs/index.html", page + "</body></html>\n");
        const auto index = open(options(scratch_.path() / ("page" + std::to_string(classes))));
        const auto snap = index->settle().snapshot;
        std::vector<std::uint32_t> asked;
        for (const auto row : indexer::resolve_symbol(*snap, "setup")) {
            asked.push_back(snap->row_node(row));
        }
        EXPECT_EQ(asked.size(), static_cast<std::size_t>(classes));
        std::vector<indexer::NameUses> uses;
        const auto taken =
            steps_of([&] { uses = indexer::unexplained_uses(*snap, asked, {.root = repo()}); });
        EXPECT_TRUE(std::ranges::all_of(
            uses, [](const auto& each) { return each.unexplained.size() == 1 && each.complete; }));
        return taken;
    };
    // Each of them still asks the index what it knows of the place: 2.7.
    // With the page read back for each of them it is 7.5.
    EXPECT_LE(growth(cost, 5), 4) << "the page is the work, and there is one";
}

/// What every question asks of all files, whatever name it is about.
class FileSteps : public IndexFixture {
protected:
    /// `files` files of Python, each in a directory of its own, as old as those of a checkout.
    void load(int files) {
        fs::remove_all(repo());
        for (int i = 0; i < files; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / "app" / ("till" + n) / ("m" + n + ".py"),
                 "def f" + n + "():\n    return 1\n");
        }
        clock_.pass(std::chrono::hours{1});
        index_ = open(options(scratch_.path() / ("cache" + std::to_string(files))));
        snap_ = index_->settle().snapshot;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

// Every directory of every path was read again for each question, to know that `os` is none.
TEST_F(FileSteps, WhatThePathsCallThingsIsReadOnce) {
    const auto cost = [&](int files) {
        load(files);
        const auto ask = [&] {
            indexer::WorkspaceWords words(*snap_, repo(), "python");
            EXPECT_TRUE(words.outside("os.path", "python"));
            EXPECT_FALSE(words.outside("app.till1", "python"));
        };
        ask();
        const auto again = steps_of(ask);
        spit(repo() / "app/till1/m1.py", "def f1():\n    return 2\n");
        snap_ = index_->settle().snapshot;
        return again + steps_of(ask); // a save that brings no file changes no path
    };
    const auto few = cost(20);
    const auto many = cost(160);
    EXPECT_GT(few, 0U);
    EXPECT_LE(many, few + few / 4);
}

// Who can write a name of Python follows from a file's language, of which there are a few: that of
// every file was compared with 56 names, four times a question, before its words were looked at.
TEST_F(FileSteps, ALanguageIsComparedOnceForAllOfItsFiles) {
    const auto cost = [&](int files) {
        load(files);
        const auto rows = indexer::resolve_symbol(*snap_, "app/till0/m0.py:f0");
        EXPECT_EQ(rows.size(), 1U);
        const indexer::NameScan scan{.root = repo(), .limit = 1, .indexed_words = true};
        const auto ask = [&] {
            const auto uses =
                indexer::unexplained_uses(*snap_, snap_->row_node(rows.front()), scan);
            EXPECT_TRUE(uses.complete);
            EXPECT_TRUE(uses.unexplained.empty());
        };
        ask();
        return steps_of(ask);
    };
    const auto few = cost(20);
    const auto many = cost(220);
    EXPECT_GT(many, few);
    // 947 with gcc, which counts more of the same than clang; there it was 8,411, and more by now,
    // when each file's language was compared, and 3,120 with clang.
    EXPECT_LE((many - few) / 200, 1'500U) << "steps of a file that stays closed";
}

/// `map` asks for all that nothing uses at once. Each of `classes` classes in a file of its own
/// has a `perform`, which itself calls, and a method of a name nobody else has.
class ManyUnused : public IndexFixture {
protected:
    /// `mark`: what the names of their own end in.
    void load(int classes, const std::string& mark = "") {
        fs::remove_all(repo());
        for (int i = 0; i < classes; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / "lib" / ("job" + n + ".rb"),
                 "class Job" + n + "\n  def perform\n    1\n  end\n\n  def again" + n + mark +
                     "\n    perform\n  end\nend\n");
        }
        index_ = open(options(scratch_.path() / ("many" + std::to_string(classes))));
        snap_ = index_->settle().snapshot;
        nodes_.clear();
        for (analysis::index::Row row = 0; row < snap_->symbols().size(); ++row) {
            nodes_.push_back(snap_->row_node(row));
        }
        ASSERT_EQ(nodes_.size(), static_cast<std::size_t>(classes) * 3);
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
    std::vector<std::uint32_t> nodes_;
};

// With each `perform` asked about at every definition of another, and that one looked for among
// all of them, the work grew with the cube: 1,000 files took 5 s, 4,000 minutes.
TEST_F(ManyUnused, NobodyAsksAboutTheDefinitionOfAnother) {
    const auto cost = [&](int classes) {
        load(classes);
        std::vector<indexer::NameUses> uses;
        const auto taken = steps_of([&] {
            uses = indexer::unexplained_uses(*snap_, nodes_,
                                             {.root = repo(), .limit = 1, .indexed_words = true});
        });
        EXPECT_TRUE(std::ranges::all_of(
            uses, [](const auto& each) { return each.none() && each.complete; }));
        return taken;
    };
    EXPECT_LE(growth(cost, 30), linear);
}

// Of a name that is no single word (`full?`, `"editor.fontSize"`) each was searched for on its own
// in every file: VS Code has 19,800 files and thousands of them, and no answer came in 90 s.
TEST_F(ManyUnused, NamesThatAreNoSingleWordAreFoundInOnePass) {
    const auto cost = [&](int classes) {
        load(classes, "?");
        std::vector<indexer::NameUses> uses;
        const auto taken = steps_of([&] {
            uses = indexer::unexplained_uses(*snap_, nodes_, {.root = repo(), .limit = 1});
        });
        EXPECT_TRUE(std::ranges::all_of(
            uses, [](const auto& each) { return each.none() && each.complete; }));
        return taken;
    };
    EXPECT_LE(growth(cost, 30), linear);
}

/// A base and `classes` classes of it in one file, each with a `state`.
class MembersOfOneBase : public NameSteps {
protected:
    /// The steps of asking about all of them at once.
    std::uint64_t cost(int classes, bool unnamed) {
        fs::remove_all(repo());
        std::string code = "class Entity:\n    def state(self):\n        return 0\n";
        for (int i = 0; i < classes; ++i) {
            code += "\n\nclass E" + std::to_string(i) +
                    "(Entity):\n    def state(self):\n        return 1\n";
        }
        spit(repo() / "app/entities.py", code);
        const auto index = open(options(scratch_.path() / ("base" + std::to_string(classes))));
        const auto snap = index->settle().snapshot;
        std::vector<std::uint32_t> asked;
        for (const auto row : indexer::resolve_symbol(*snap, "state")) {
            asked.push_back(snap->row_node(row));
        }
        EXPECT_EQ(asked.size(), static_cast<std::size_t>(classes) + 1);
        std::vector<indexer::NameUses> uses;
        const auto taken =
            steps_of([&] { uses = indexer::unexplained_uses(*snap, asked, {.root = repo()}); });
        EXPECT_TRUE(
            std::ranges::all_of(uses, [&](const auto& each) { return each.unnamed() == unnamed; }));
        return taken;
    }
};

// Hundreds of entities are made of one base and each has a `state`. Which of the others a
// definition has to do with was looked for from the base down: too many, so every one was asked of
// every other. Each has a few types above it.
TEST_F(MembersOfOneBase, AreNotAskedAboutEachOther) {
    EXPECT_LE(growth([&](int classes) { return cost(classes, true); }, 280), linear)
        << "past the 256 types that a walk goes";
}

// Past its time nothing in a file is proven, so each place may be any of them, also those of which
// as much was found as is looked for: 2,240 were gone through at 2,240 places.
TEST_F(MembersOfOneBase, AreDoneWithOnceInAFileWhoseTimeIsUp) {
    // It is up after some of the places: a file that has none at its first is not read at all.
    const analysis::test::HeldClock late{std::chrono::milliseconds{100}};
    EXPECT_LE(growth([&](int classes) { return cost(classes, false); }, 280), linear);
}

// Whether a script holds a template of another language was looked for in all of it, to be asked
// about a name beside them.
TEST_F(NameSteps, ATemplateIsReadForWhatStandsInIt) {
    const auto cost = [&](const std::string& beside, const std::string& within) {
        fs::remove_all(repo());
        spit(repo() / "web/box.js",
             "class Box {\n  total() {\n    return 1;\n  }\n}\nnew Box();\n");
        std::string code = "const all = { " + beside + ": 1 };\n";
        for (int i = 0; i < 100; ++i) {
            const auto n = std::to_string(i);
            code +=
                "const q" + n + " = sql`SELECT " + within + n + " FROM t" + n + " WHERE a = 1`;\n";
        }
        code += "const last = sql`SELECT " + within + " FROM t`;\n";
        spit(repo() / "web/use.js", code);
        const auto index = open(options(scratch_.path() / beside));
        const auto snap = index->settle().snapshot;
        const auto total =
            snap->row_node(indexer::resolve_symbol(*snap, "web/box.js:Box.total").front());
        std::vector<indexer::NameUses> uses;
        const auto taken = steps_of(
            [&] { uses = indexer::unexplained_uses(*snap, std::vector{total}, {.root = repo()}); });
        EXPECT_TRUE(uses.front().complete);
        return taken;
    };
    const auto beside = cost("total", "other");
    const auto within = cost("other", "total");
    EXPECT_LT(static_cast<double>(beside) * 1.5, static_cast<double>(within));
}

// The deadline ended the search, and to write down for each symbol which files were not read took
// a minute more, and gigabytes.
TEST_F(ManyUnused, WhatTheDeadlineLeftIsWrittenDownOnce) {
    const auto cost = [&](int classes) {
        load(classes);
        std::vector<indexer::NameUses> uses;
        std::size_t polls = 0;
        const auto taken = steps_of([&] {
            uses = indexer::unexplained_uses(
                *snap_, nodes_,
                {.root = repo(), .limit = 1, .expired = [&] { return ++polls > nodes_.size(); }});
        });
        EXPECT_TRUE(std::ranges::all_of(uses, [&](const auto& each) {
            return !each.complete && each.unread == static_cast<std::size_t>(classes);
        }));
        return taken;
    };
    EXPECT_LE(growth(cost, 30), linear);
}

// A method that every class of a base overrides is renamed in all of them: what else has its name
// was listed again for each, and what the classes of the file name as their bases read again.
TEST_F(NameSteps, WhatAFamilyHasInCommonIsLookedUpOnce) {
    const auto cost = [&](int classes) {
        fs::remove_all(repo());
        std::string code = "class Shape:\n    def area(self):\n        return 0\n";
        for (int i = 0; i < classes; ++i) {
            code += "\n\nclass S" + std::to_string(i) +
                    "(Shape):\n    def area(self):\n        return 1\n";
        }
        spit(repo() / "app/shapes.py", code);
        const auto index = open(options(scratch_.path() / ("family" + std::to_string(classes))));
        const auto snap = index->settle().snapshot;
        const auto area = snap->row_node(indexer::resolve_symbol(*snap, "Shape.area").front());
        indexer::NameFamily family;
        const auto taken =
            steps_of([&] { family = indexer::name_family(*snap, area, {.root = repo()}); });
        EXPECT_EQ(family.nodes.size(), static_cast<std::size_t>(classes) + 1);
        EXPECT_EQ(family.together.size(), static_cast<std::size_t>(classes) + 1);
        EXPECT_TRUE(family.outside.empty());
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// A getter and its setter are one symbol, and of what else has the name each such pair kept a list
// of its own: with 4,000 classes `map` of what is unused took 1.3 GB.
TEST_F(NameSteps, WhatElseHasTheNameIsKeptOnceForAllOfIt) {
    const auto cost = [&](int classes) {
        fs::remove_all(repo());
        std::string code;
        for (int i = 0; i < classes; ++i) {
            code += "export class Of" + std::to_string(i) +
                    " {\n  get amount() { return 1; }\n  set amount(v) {}\n}\n";
        }
        spit(repo() / "src/all.ts", code);
        const auto index = open(options(scratch_.path() / ("pairs" + std::to_string(classes))));
        const auto snap = index->settle().snapshot;
        const auto rows = indexer::resolve_symbol(*snap, "amount");
        EXPECT_EQ(rows.size(), static_cast<std::size_t>(classes) * 2);
        const indexer::NameScan scan{.root = repo()};
        indexer::NamesakeLists lists;
        indexer::SymbolParts parts(*snap, scan);
        std::deque<indexer::NameSubject> subjects;
        const auto taken = steps_of([&] {
            for (const auto row : rows) {
                subjects.emplace_back(*snap, snap->row_node(row), lists, parts);
            }
        });
        EXPECT_EQ(subjects.back().parts().size(), 2U);
        EXPECT_EQ(static_cast<std::size_t>(std::ranges::distance(subjects.back().namesakes())),
                  rows.size() - 2);
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// What a generated `models/index.ts` hands on was asked of each of its lines, and for each of them
// every file it imports was gone through: 60 files that take the last of 2,000 cost 32 s.
TEST_F(NameSteps, AFileThatHandsOnThousandsIsGoneThroughOnce) {
    const auto cost = [&](int models) {
        fs::remove_all(repo());
        std::string barrel;
        for (int i = 0; i < models; ++i) {
            const auto n = std::to_string(i);
            barrel += "export * from './m" + n + "';\n";
            spit(repo() / ("models/m" + n + ".ts"), "export class M" + n + " {}\n");
        }
        spit(repo() / "models/index.ts", barrel);
        const auto last = "M" + std::to_string(models - 1);
        for (int i = 0; i < 4; ++i) {
            spit(repo() / ("api/use" + std::to_string(i) + ".ts"),
                 "import { " + last + " } from '../models';\n");
        }
        const auto index = open(options(scratch_.path() / ("barrel" + std::to_string(models))));
        const auto snap = index->settle().snapshot;
        const auto node = snap->row_node(indexer::resolve_symbol(*snap, last).front());
        indexer::NameUses uses;
        const auto taken = steps_of([&] {
            uses = indexer::unexplained_uses(*snap, node, {.root = repo(), .indexed_words = true});
        });
        EXPECT_EQ(uses.taken.size(), 4U);
        EXPECT_TRUE(uses.unexplained.empty());
        return taken;
    };
    EXPECT_LE(growth(cost, 60), linear);
}

// Each line of a barrel was held against all that the barrel imports, once for the files that have
// the name and once for the one it names.
TEST_F(NameSteps, ABarrelOfModulesThatAllHaveTheNameIsGoneThroughOnce) {
    const auto cost = [&](int modules) {
        fs::remove_all(repo());
        std::string barrel;
        for (int i = 0; i < modules; ++i) {
            const auto n = std::to_string(i);
            barrel += "export * from './m" + n + "';\n";
            spit(repo() / ("lib/m" + n + ".ts"), "export function shut() {}\n");
        }
        spit(repo() / "lib/index.ts", barrel);
        const std::string use = "import { shut } from './lib';\n";
        spit(repo() / "use.ts", use);
        const auto index = open(options(scratch_.path() / ("shut" + std::to_string(modules))));
        const auto snap = index->settle().snapshot;
        const indexer::NameScan scan{.root = repo()};
        indexer::NamesakeLists lists;
        indexer::SymbolParts parts(*snap, scan);
        const auto row = indexer::resolve_symbol(*snap, "lib/m0.ts:shut").front();
        const indexer::NameSubject subject(*snap, snap->row_node(row), lists, parts);
        indexer::WorkspaceWords words(*snap, repo(), "typescript");
        indexer::FileNames names(*snap, *snap->file_index("use.ts"), use, words, {});
        const auto at = static_cast<std::uint32_t>(use.find("shut"));
        auto verdict = indexer::NameVerdict::known;
        const auto taken = steps_of([&] { verdict = names.of(subject, at, at + 4); });
        EXPECT_EQ(verdict, indexer::NameVerdict::open) << "each of them has one";
        return taken;
    };
    EXPECT_LE(growth(cost, 40), linear);
}

// Which file an import names was looked for at each call of what it brings, among the edges to all
// that the file defines: of 8,000 calls in one file 4,800 were left unproven after two seconds,
// and a rename refused.
TEST_F(NameSteps, WhatAnImportNamesIsLookedForOnceAFile) {
    const auto cost = [&](int calls) {
        fs::remove_all(repo());
        spit(repo() / "app/till.py", "def total():\n    return 1\n");
        std::string code = "from app.till import total\n";
        for (int i = 0; i < calls; ++i) {
            code += "\n\ndef f" + std::to_string(i) + "():\n    return total()\n";
        }
        spit(repo() / "app/use.py", code);
        const auto index = open(options(scratch_.path() / ("calls" + std::to_string(calls))));
        const auto snap = index->settle().snapshot;
        const auto total = snap->row_node(indexer::resolve_symbol(*snap, "total").front());
        std::vector<indexer::SitePlace> places;
        for (const auto& site : indexer::reference_sites(*snap, total)) {
            places.push_back({site.file, site.begin, site.certain});
        }
        EXPECT_EQ(places.size(), static_cast<std::size_t>(calls) + 1);
        std::vector<indexer::SiteMeaning> meanings;
        const auto taken = steps_of(
            [&] { meanings = indexer::site_meanings(*snap, total, places, {.root = repo()}); });
        EXPECT_EQ(std::ranges::count(meanings, indexer::SiteMeaning::listed), calls);
        // The import, which is read by itself.
        EXPECT_EQ(std::ranges::count(meanings, indexer::SiteMeaning::subject), 1);
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// Each use by another name was held against each import and each file that the scope uses: of 2,000
// modules that all have a `run` a rename of one took its whole time to list its uses.
TEST_F(NameSteps, WhichImportAUseGoesByIsNoQuestionToEachOfThem) {
    const auto cost = [&](int modules) {
        fs::remove_all(repo());
        std::string imports;
        std::string calls;
        for (int i = 0; i < modules; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / ("m" + n + ".ts"), "export function run() {}\n");
            imports += "import { run as r" + n + " } from './m" + n + "';\n";
            calls += "r" + n + "();\n";
        }
        spit(repo() / "use.ts", imports + calls);
        const auto index = open(options(scratch_.path() / ("runs" + std::to_string(modules))));
        const auto snap = index->settle().snapshot;
        const auto run = snap->row_node(indexer::resolve_symbol(*snap, "m0.ts:run").front());
        std::vector<indexer::ReferenceSite> sites;
        const auto taken = steps_of([&] { sites = indexer::alias_sites(*snap, run); });
        EXPECT_EQ(sites.size(), 1U);
        return taken;
    };
    EXPECT_LE(growth(cost, 40), linear);
}

} // namespace
} // namespace ulsp::test
