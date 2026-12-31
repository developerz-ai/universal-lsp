// A method of a mixin that runs instead of one of the class it is mixed into: neither names the
// other, and the class that has both ties them (resolve/overrides_mixed.cpp).
#include "override_edges.hpp"
#include "random_saves.hpp"
#include "save_replay.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Files;
using test::overrides;

const std::string kPhpModel =
    "<?php\nclass Model {\n    public function delete() { $this->perform(); }\n"
    "    protected function perform() {}\n}\n";

TEST(MixinOverrides, TheClassThatHasBothTiesThem) {
    test::expect_overrides({
        {"php",
         {{"a.php", kPhpModel + "trait Soft { protected function perform() {} }\n"
                                "class User extends Model { use Soft; }\n"}},
         "Soft::perform>Model::perform"},
        {"php, over three files, by a name of its own",
         {{"app/Model.php", "<?php\nnamespace App;\nclass Model { function perform() {} }\n"},
          {"lib/Soft.php", "<?php\nnamespace Lib;\ntrait Soft { function perform() {} }\n"},
          {"app/User.php", "<?php\nnamespace App;\nuse Lib\\Soft as Gentle;\n"
                           "class User extends Model { use Gentle; }\n"},
          {"composer.json", R"({"autoload": {"psr-4": {"App\\": "app/", "Lib\\": "lib/"}}})"}},
         "Lib\\Soft::perform>App\\Model::perform"},
        {"php, a trait that uses the trait",
         {{"a.php", kPhpModel + "trait Soft { function perform() {} }\ntrait Softer { use Soft; }\n"
                                "class User extends Model { use Softer; }\n"}},
         "Soft::perform>Model::perform"},
        {"ruby",
         {{"a.rb", "class Base\n  def prepare; end\nend\nmodule Loud\n  def prepare; end\nend\n"
                   "class Exact < Base\n  include Loud\nend\n"}},
         "Loud::prepare>Base::prepare"},
        {"ruby, before the class's own",
         {{"a.rb", "module Loud\n  def prepare; end\nend\n"
                   "class Exact\n  prepend Loud\n  def prepare; end\nend\n"}},
         "Loud::prepare>Exact::prepare"},
    });
}

TEST(MixinOverrides, NothingTiesThem) {
    test::expect_overrides({
        {"no class has the trait",
         {{"a.php", kPhpModel + "trait Soft { function perform() {} }\n"}},
         ""},
        {"the class that has it has no such base",
         {{"a.php",
           kPhpModel + "trait Soft { function perform() {} }\nclass User { use Soft; }\n"}},
         ""},
        {"the class has one of its own",
         {{"a.php", kPhpModel + "trait Soft { function perform() {} }\n"
                                "class User extends Model { use Soft; function perform() {} }\n"}},
         "User::perform>Model::perform User::perform>Soft::perform"},
        {"ruby: a module that extends a class",
         {{"a.rb", "class Base\n  def prepare; end\nend\nmodule Loud\n  def prepare; end\nend\n"
                   "class Exact < Base\n  extend Loud\nend\n"}},
         ""},
    });
}

// The mixin's file is told anew when the class that takes it in changes.
TEST(MixinOverrides, AChangeOfTheClassReachesTheMixin) {
    const std::string user = "<?php\nnamespace App;\nclass User";
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"composer.json", R"({"autoload": {"psr-4": {"App\\": "app/"}}})"},
                {"app/Model.php", "<?php\nnamespace App;\nclass Model { function perform() {} }\n"},
                {"app/Soft.php", "<?php\nnamespace App;\ntrait Soft { function perform() {} }\n"},
                {"app/User.php", user + " { use Soft; }\n"}});
    EXPECT_EQ(overrides(test::reference_edges(g)), "");
    test::feed(g, "app/User.php", user + " extends Model { use Soft; }\n");
    g.settle();
    EXPECT_EQ(overrides(test::reference_edges(g)), "App\\Soft::perform>App\\Model::perform");
    test::feed(g, "app/User.php", user + " extends Model {}\n");
    g.settle();
    EXPECT_EQ(overrides(test::reference_edges(g)), "");
}

void check_trait_users(bool nested, bool rank) {
    auto trait = std::string("<?php\nnamespace Lib;\ntrait Soft { function perform() {} }\n");
    if (nested) {
        // Even this provable direct target must not leak out of an incomplete nested walk.
        trait += "trait Softer { use Soft; }\nclass DirectBase { function perform() {} }\n"
                 "class Direct extends DirectBase { use Soft; }\n";
    }
    Files files{{"composer.json", R"({"autoload": {"psr-4": {"Lib\\": "lib/"}}})"},
                {"lib/Soft.php", trait}};
    // The bound counts inclusion rows, not files. Keep 257 distinct classes and bases, but
    // avoid resolving 257 separate source units. The last file can still cross the cap alone.
    constexpr int kFiles = 17;
    constexpr int kUsersPerFile = 16;
    const std::string mixin = nested ? "Softer" : "Soft";
    std::vector<std::string> paths;
    for (int file = 0; file < kFiles; ++file) {
        const auto& path = paths.emplace_back(
            "user" + std::to_string(1000 + (rank ? kFiles - 1 - file : file)) + ".php");
        auto& text = files[path];
        text = "<?php\nuse Lib\\" + mixin + ";\n";
        for (int i = file * kUsersPerFile; i < (file + 1) * kUsersPerFile && i < 257; ++i) {
            const auto suffix = std::to_string(i);
            text += "class Base" + suffix + " { function perform() {} }\nclass User" + suffix +
                    " extends Base" + suffix + " { use " + mixin + "; }\n";
        }
    }
    const auto& boundary = paths.back();
    const auto original = files.at(boundary);
    const std::string below_cap = "<?php\nclass User256 {}\n";
    using Targets = std::vector<std::string>;
    const auto answer = [](const graph::CodeGraph& g) {
        const auto& r = g.resolver();
        const auto file = *r.find("lib/Soft.php");
        Targets targets;
        for (const auto& e : r.edges(file)) {
            if (e.kind != graph::EdgeKind::overrides) {
                continue;
            }
            EXPECT_EQ(e.provenance, graph::Provenance::resolved);
            EXPECT_EQ(e.candidates, 0U);
            EXPECT_EQ(test::place_of(r, {file, e.from_def}).name, "Lib\\Soft::perform");
            targets.emplace_back(test::place_of(r, e.to).name);
        }
        std::ranges::sort(targets);
        return std::pair(std::move(targets), r.resolution(file).over_cap);
    };
    test::ExtractedFiles extracted;
    const auto over = std::pair(Targets{}, 1U);
    auto under = std::pair(Targets{}, 0U);
    for (int i = 0; i < 256; ++i) {
        under.first.push_back("Base" + std::to_string(i) + "::perform");
    }
    if (nested) {
        under.first.emplace_back("Lib\\DirectBase::perform");
    }
    std::ranges::sort(under.first);
    // Both path ranks have the same qualified targets. Check the clean oracle once per shape.
    if (!rank) {
        for (bool capped : {true, false}) {
            files[boundary] = capped ? original : below_cap;
            graph::CodeGraph fresh{parse::LanguageRegistry::builtin()};
            test::load(fresh, files, extracted);
            EXPECT_EQ(answer(fresh), capped ? over : under);
        }
        files[boundary] = original;
    }
    for (bool reverse : {false, true}) {
        SCOPED_TRACE(reverse);
        graph::CodeGraph saved{parse::LanguageRegistry::builtin()};
        test::feed(saved, "composer.json", files.at("composer.json"), extracted);
        test::feed(saved, "lib/Soft.php", trait, extracted);
        for (std::size_t file = 0; file < paths.size(); ++file) {
            const auto& path = paths[reverse ? paths.size() - 1 - file : file];
            test::feed(saved, path, files.at(path), extracted);
        }
        saved.settle();
        EXPECT_EQ(answer(saved), over);
        for (bool capped : {false, true}) {
            test::feed(saved, boundary, capped ? original : below_cap, extracted);
            saved.settle();
            EXPECT_EQ(answer(saved), capped ? over : under);
        }
    }
}

TEST(SaveEquivalence, PhpTraitUsersCrossTheCap) {
    for (bool nested : {false, true}) {
        for (bool rank : {false, true}) {
            SCOPED_TRACE(testing::Message() << nested << ' ' << rank);
            check_trait_users(nested, rank);
        }
    }
}

TEST(SaveEquivalence, PhpDistinctTraitsCrossTheCap) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    std::string traits = "<?php\ntrait T0 { function perform() {} }\n";
    for (int i = 1; i < 64; ++i) {
        traits += "trait T" + std::to_string(i) + " { use T" + std::to_string(i - 1) + "; }\n";
    }
    const std::string base = "class Base { function perform() {} }\n";
    const auto check = [&](bool capped) {
        const auto file = *g.resolver().find("a.php");
        EXPECT_EQ(overrides(test::reference_edges(g)), capped ? "" : "T0::perform>Base::perform");
        EXPECT_EQ(g.resolver().resolution(file).over_cap, capped ? 1U : 0U);
    };
    for (bool capped : {false, true, false}) {
        test::feed(g, "a.php",
                   traits + (capped ? "trait T64 { use T63; }\n" : "") + base +
                       "class User extends Base { use T" + (capped ? "64" : "63") + "; }\n");
        g.settle();
        check(capped);
    }
}

TEST(SaveEquivalence, MinimalReplay) {
    using Saves = test::RandomSaves;
    const test::Project files{{"a.ts", "function pay() {}\n"}, {"b.ts", "function other() {}\n"}};
    const test::SaveReplay minimal{{{"a.ts", 9, "pay", "payz"}}, {{"a.ts", 9, "payz", "payzz"}}};
    auto noisy = minimal;
    noisy.insert(noisy.begin(), std::vector<test::HeadEdit>{{"b.ts", 9, "other", "otherz"}});
    noisy.back().push_back({"b.ts", 0, "function", "function "});
    const auto mismatch = [](const test::Project& project) -> std::string {
        return project.at("a.ts").find("payzz") == std::string::npos ? "" : "injected";
    };
    const auto reproduces = [&](const test::SaveReplay& trial) {
        return Saves::reproduces(files, test::Start::restored, trial, mismatch, "injected");
    };
    ASSERT_TRUE(reproduces(noisy));
    EXPECT_EQ(test::minimize_saves(noisy, reproduces), minimal);
    EXPECT_FALSE(reproduces({minimal.back()}));
    EXPECT_FALSE(reproduces({minimal.front()}));
    EXPECT_FALSE(reproduces({{}, minimal.front(), minimal.back()}));
    EXPECT_FALSE(reproduces({minimal.front(), minimal.back(), noisy.front()}));
    noisy.front().front().from = "wrong";
    EXPECT_FALSE(reproduces(noisy));
    noisy.front().front().byte = files.at("b.ts").size() + 1;
    EXPECT_FALSE(reproduces(noisy));
}

} // namespace
