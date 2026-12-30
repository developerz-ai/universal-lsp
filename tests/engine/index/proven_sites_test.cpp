// One edge stands for all that a function writes one name for, and says of none of them that it is
// proven: `till().open()` beside `other().open()`. The resolver says it of each (resolve
// ProvenRefs), the index keeps it, and every list of uses goes by it.
#include "../workspace/fake_watcher.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/trusted_sites.hpp"
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

const std::string kTill = "export class Till { open() { return 1; } }\n"
                          "export class Door { open() { return 2; } }\n"
                          "export function till(): Till { return new Till(); }\n";
const std::string kUse = "import { till } from './till';\nimport { other } from './lib';\n"
                         "export function calls() {\n  till().open();\n  other().open();\n}\n";
const std::string kAny = "export function other(): any { return 1; }\n";

std::string gives(const std::string& type) {
    return "import { " + type + " } from './till';\nexport function other(): " + type +
           " { return new " + type + "(); }\n";
}

class ProvenSites : public NameUses {
protected:
    /// One without a watcher looks at the disk once, as it starts, and hears of no save().
    std::unique_ptr<indexer::WorkspaceIndex> index_to_ask() override {
        auto o = options();
        o.watcher = [this](const fs::path&) { return fake_watcher(kernel_); };
        return open(std::move(o));
    }

    /// `use.ts:4 till.ts:Till.open`, `use.ts:5 ?`: what the index keeps of single references.
    static std::vector<std::string> kept(const indexer::IndexSnapshot& snap) {
        std::vector<std::string> out;
        for (const auto& record : snap.files()) {
            for (const auto& [ref, id] : record->resolved.proven_refs) {
                const auto line = record->extracted->facts().refs.range[ref].start_line + 1;
                const auto node = snap.graph().dense(id);
                std::string means = "?";
                if (node) {
                    const auto to = indexer::view(snap, *node);
                    means = to.path + ":" + to.name;
                } else if (id != 0) {
                    means = "a node that is gone";
                }
                out.push_back(record->path + ":" + std::to_string(line) + " " + means);
            }
        }
        return out;
    }

    /// The same of an index that is built now.
    std::vector<std::string> fresh() {
        const TempDir none;
        return kept(*open(options(none.path()))->settle().snapshot);
    }

    void save(const std::string& path, const std::string& text) {
        spit(repo() / path, text);
        kernel_.path(path);
        clock_.pass(std::chrono::hours{1});
        const auto report = index_->settle();
        EXPECT_NE(report.changed, 0U) << path << " was not read again";
        snap_ = report.snapshot;
    }

    void TearDown() override { index_.reset(); } // it refers to kernel_

private:
    FakeKernel kernel_;
};

using Kept = std::vector<std::string>;

TEST_F(ProvenSites, FollowEachSave) {
    load({{"till.ts", kTill}, {"use.ts", kUse}, {"lib.ts", kAny}});
    const Kept one{"use.ts:4 till.ts:Till.open", "use.ts:5 ?"};
    const Kept each{"use.ts:4 till.ts:Till.open", "use.ts:5 till.ts:Door.open"};
    EXPECT_EQ(kept(*snap_), one);
    save("lib.ts", gives("Till"));
    EXPECT_EQ(kept(*snap_), Kept{}) << "all of them mean the same";
    save("lib.ts", gives("Door"));
    EXPECT_EQ(kept(*snap_), each);
    EXPECT_EQ(kept(*snap_), fresh());
    save("lib.ts", kAny);
    EXPECT_EQ(kept(*snap_), one);
    // A save that only moves text looks nothing up again.
    save("use.ts", "// said\n" + kUse);
    EXPECT_EQ(kept(*snap_), (Kept{"use.ts:5 till.ts:Till.open", "use.ts:6 ?"}));
    EXPECT_EQ(kept(*snap_), fresh());
}

// `impl Till` has no edge. Not told of, it was in doubt wherever a trait's `impl` stands beside it,
// and the whole file was parsed to say of it what the index knew.
TEST_F(ProvenSites, ABareImplIsAUseAsTheOthersBesideIt) {
    load({{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "pub struct Till;\nimpl Till {\n    pub fn open(&self) {}\n}\n"
                         "impl Default for Till {\n    fn default() -> Till {\n        Till\n"
                         "    }\n}\n"}});
    EXPECT_EQ(kept(*snap_), Kept{});
}

TEST_F(ProvenSites, AreInTheCache) {
    load({{"till.ts", kTill},
          {"use.ts", kUse},
          {"lib.ts", gives("Door")},
          {"go.mod", "module a\n"}});
    const auto before = kept(*snap_);
    ASSERT_EQ(before.size(), 2U);
    ASSERT_TRUE(index_->checkpoint().has_value());
    index_.reset();
    index_ = index_to_ask();
    index_->load_answers();
    snap_ = index_->snapshot();
    EXPECT_EQ(kept(*snap_), before);
    save("use.ts", "// said\n" + kUse);
    EXPECT_EQ(kept(*snap_), (Kept{"use.ts:5 till.ts:Till.open", "use.ts:6 till.ts:Door.open"}));
    // The definitions of till.ts take other rows, and use.ts is not looked up again.
    save("till.ts", "export class Purse { count = 1; }\n" + kTill);
    EXPECT_EQ(kept(*snap_), fresh());
    ASSERT_TRUE(index_->checkpoint().has_value());
    index_.reset();
    index_ = index_to_ask();
    index_->load_answers();
    EXPECT_EQ(kept(*index_->snapshot()), kept(*snap_));
}

/// `boxes.py:11`: what the index is certain of as long as no `box` of fakes.py is a Box.
class TrustedSites : public ProvenSites {
protected:
    static std::vector<std::string> trusted(const indexer::IndexSnapshot& snap,
                                            std::uint32_t node) {
        std::vector<std::string> out;
        for (const auto& s : indexer::trusted_sites(snap, node)) {
            out.push_back(snap.files()[s.file]->path + ":" + std::to_string(s.line + 1));
        }
        return out;
    }
};

TEST_F(TrustedSites, FollowEachSaveAndAreInTheCache) {
    const std::string stranger = "def fake(box, gate):\n    box.gate = gate\n";
    load({{"boxes.py", "class Gate:\n    def shut(self):\n        return 1\n\n\n"
                       "class Box:\n    def __init__(self):\n        self.gate = Gate()\n\n"
                       "    def use(self):\n        self.gate.shut()\n"},
          {"fakes.py", "LIMIT = 3\n"},
          {"fences.py", "class Fence:\n    def shut(self):\n        return 2\n"},
          {"doors.py", "def shut():\n    return 3\n"}});
    EXPECT_EQ(trusted(*snap_, node("Gate.shut")), Kept{});
    save("fakes.py", stranger);
    const Kept one{"boxes.py:11"};
    EXPECT_EQ(trusted(*snap_, node("Gate.shut")), one);
    EXPECT_EQ(trusted(*snap_, node("Fence.shut")), one) << "what is written may be a Fence";
    EXPECT_EQ(trusted(*snap_, node("doors.py:shut")), Kept{}) << "it is an object";
    const auto sites = indexer::reference_sites(*snap_, node("Gate.shut"));
    ASSERT_EQ(sites.size(), 1U);
    EXPECT_TRUE(sites.front().certain) << "an answer goes by the edge";
    ASSERT_TRUE(index_->checkpoint().has_value());
    index_.reset();
    index_ = index_to_ask();
    index_->load_answers();
    snap_ = index_->snapshot();
    EXPECT_EQ(trusted(*snap_, node("Gate.shut")), one);
    save("fakes.py", "LIMIT = 3\n");
    EXPECT_EQ(trusted(*snap_, node("Gate.shut")), Kept{});
}

/// `4 5?`: the lines of use.ts where `spec` is used, with a `?` where that is not proven.
class SitesOf : public ProvenSites {
protected:
    std::string sites(const std::string& spec) const {
        std::string out;
        for (const auto& s : indexer::reference_sites(*snap_, node(spec))) {
            if (snap_->files()[s.file]->path == "use.ts" && !s.import) {
                out +=
                    (out.empty() ? "" : " ") + std::to_string(s.line + 1) + (s.certain ? "" : "?");
            }
        }
        return out;
    }
};

TEST_F(SitesOf, AreProvenOneByOne) {
    load({{"till.ts", kTill}, {"use.ts", kUse}, {"lib.ts", kAny}});
    EXPECT_EQ(sites("till.ts:Till.open"), "4 5?");
    save("lib.ts", gives("Till"));
    EXPECT_EQ(sites("till.ts:Till.open"), "4 5");
    save("lib.ts", gives("Door"));
    EXPECT_EQ(sites("till.ts:Till.open"), "4") << "the other is proven to be a Door's";
    EXPECT_EQ(sites("till.ts:Door.open"), "5");
    save("lib.ts", kAny);
    EXPECT_EQ(sites("till.ts:Till.open"), "4 5?");
}

// The call by the import's name is what makes the edge, and proves none of the others.
TEST_F(SitesOf, BesideACallByAnotherName) {
    load({{"till.ts", "export function open() { return 1; }\n"},
          {"use.ts", "import { open as start } from './till';\nimport { other } from 'lib';\n"
                     "export function calls() {\n  start();\n  other().open();\n}\n"}});
    EXPECT_EQ(sites("till.ts:open"), "5?");
}

} // namespace
} // namespace ulsp::test
