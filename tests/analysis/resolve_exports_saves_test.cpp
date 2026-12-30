// Whether a definition of a module is handed on is news to those that import it by its name. A
// barrel's own goes before what its `export *` has where a word or a clause exports it, and is
// nobody else's where none does: so `export` put on, or taken off, is another answer, with no
// definition that comes or goes.
#include "one_save.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Save;

const std::string kStar = "export * from './a';\n";
const std::string kPrivate = "function open() {}\n";
const std::string kShown = "export function open() {}\n";
const std::string kUse = "import { open } from './hub';\nfunction go() { open(); }\n";

/// A user of hub.ts beside './a', which has an `open` too, before and after a save of the hub.
Save of_the_hub(std::string name, std::string before, std::string after,
                test::Project others = {{"u.ts", kUse}}) {
    others.insert({{"a.ts", kShown}, {"hub.ts", std::move(before)}});
    return {std::move(name), std::move(others), {{"hub.ts", std::move(after)}}};
}

const std::string kRustUse = "use crate::hub::open;\n\npub fn go() {\n    open();\n}\n";

/// A crate whose hub hands on all of src/a.rs, before and after a save of that.
Save of_rust(std::string name, const std::string& before, const std::string& after) {
    return {std::move(name),
            {{"Cargo.toml", "[package]\nname = \"k\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"},
             {"src/lib.rs", "pub mod a;\npub mod hub;\npub mod user;\n"},
             {"src/hub.rs", "pub use crate::a::*;\n"},
             {"src/user.rs", kRustUse},
             {"src/a.rs", before}},
            {{"src/a.rs", after}}};
}

/// One crate that calls what another has, before and after a save of that.
Save of_a_crate(std::string name, const std::string& before, const std::string& after) {
    const std::string package = "[package]\nversion = \"0.1.0\"\nedition = \"2021\"\nname = ";
    return {std::move(name),
            {{"Cargo.toml", "[workspace]\nmembers = [\"app\", \"kit\"]\n"},
             {"kit/Cargo.toml", package + "\"kit\"\n"},
             {"app/Cargo.toml", package + "\"app\"\n[dependencies]\nkit = { path = \"../kit\" }\n"},
             {"app/src/lib.rs", "use kit::open;\n\npub fn go() {\n    open();\n}\n"},
             {"kit/src/lib.rs", before}},
            {{"kit/src/lib.rs", after}}};
}

const std::string kTill = "class Till {\n  open() {}\n  static open() {}\n}\n";
/// Users of the hub's default: as it is, and through a barrel.
const test::Project kOfTheDefault{
    {"u.ts", "import Till from './hub';\nfunction go() { Till.open(); }\n"},
    {"face.ts", "export { default as till } from './hub';\n"},
    {"v.ts", "import { till } from './face';\nfunction go() { till.open(); }\n"}};
const test::Project kOfTheModule{
    {"u.js", "const Till = require('./hub');\nfunction go() { Till.open(); }\n"}};

const std::vector<Save> kSaves{
    of_the_hub("ItMakesItsDefault", kTill + "export default Till;\n",
               kTill + "export default new Till();\n", kOfTheDefault),
    of_the_hub("ItMakesItsDefaultNoMore", kTill + "export default new Till();\n",
               kTill + "export default Till;\n", kOfTheDefault),
    of_the_hub("ItMakesAnother", kTill + "class Door { open() {} }\nexport default new Till();\n",
               kTill + "class Door { open() {} }\nexport default new Door();\n", kOfTheDefault),
    of_the_hub("CommonJsHandsOnWhatItMakes", kTill + "module.exports = Till;\n",
               kTill + "module.exports = new Till();\n", kOfTheModule),
    of_the_hub("CommonJsHandsOnTheClass", kTill + "module.exports = new Till();\n",
               kTill + "module.exports = Till;\n", kOfTheModule),
    of_the_hub("TheWordGoes", kStar + kShown, kStar + kPrivate),
    of_the_hub("TheWordComes", kStar + kPrivate, kStar + kShown),
    of_the_hub("TheClauseGoes", kStar + kPrivate + "export { open };\n", kStar + kPrivate),
    of_the_hub("TheClauseComes", kStar + kPrivate, kStar + kPrivate + "export { open };\n"),
    of_the_hub("TheClauseCallsItOtherwise", kStar + kPrivate + "export { open };\n",
               kStar + kPrivate + "export { open as run };\n"),
    of_the_hub("ItIsTheDefaultInstead", kStar + kShown,
               kStar + "export default function open() {}\n"),
    of_the_hub("ItIsNoMoreTheDefaultAlone", kStar + "export default function open() {}\n",
               kStar + kShown),
    of_the_hub("AClauseMakesItTheDefault", kStar + kPrivate + "export { open };\n",
               kStar + kPrivate + "export default open;\n"),
    of_the_hub("TheStarComesBesideAPrivateOne", kPrivate, kStar + kPrivate),
    of_the_hub("TheStarGoesBesideAPrivateOne", kStar + kPrivate, kPrivate),
    // Which hands on no name that anybody here could tell.
    of_the_hub("AStarOfNoFileComesBesideAPrivateOne", kPrivate,
               "export * from './gen';\n" + kPrivate),
    of_the_hub("AStarOfNoFileGoesBesideAPrivateOne", "export * from './gen';\n" + kPrivate,
               kPrivate),
    of_the_hub("AnotherOfTheNameIsHandedOn", kPrivate, "export { open } from './a';\n" + kPrivate),
    of_the_hub("AnotherOfTheNameIsHandedOnNoMore", "export { open } from './a';\n" + kPrivate,
               kPrivate),
    of_the_hub("TheWordGoesBehindAnotherStar", kStar + kShown, kStar + kPrivate,
               {{"top.ts", "export * from './hub';\n"},
                {"u.ts", "import { open } from './top';\nfunction go() { open(); }\n"}}),
    of_the_hub("TheWordGoesBehindAnotherName", kStar + kShown, kStar + kPrivate,
               {{"top.ts", "export { open as run } from './hub';\n"},
                {"u.ts", "import { run } from './top';\nfunction go() { run(); }\n"}}),
    of_the_hub("TheWordGoesOfAMemberOfAModule", kStar + kShown, kStar + kPrivate,
               {{"u.ts", "import * as hub from './hub';\nfunction go() { hub.open(); }\n"}}),
    {"TheWordGoesOfAType",
     {{"a.ts", "export interface Till {}\n"},
      {"hub.ts", kStar + "export interface Till {}\n"},
      {"u.ts", "import { Till } from './hub';\nfunction go(t: Till) {}\n"}},
     {{"hub.ts", kStar + "interface Till {}\n"}}},
    of_rust("PubGoes", "pub fn open() {}\n", "fn open() {}\n"),
    of_rust("PubComes", "fn open() {}\n", "pub fn open() {}\n"),
    of_a_crate("PubIsOfTheCrateAlone", "pub fn open() {}\n", "pub(crate) fn open() {}\n"),
    of_a_crate("PubIsOfAllAgain", "pub(crate) fn open() {}\n", "pub fn open() {}\n")};

class ExportsOnSave : public testing::TestWithParam<Save> {};

TEST_P(ExportsOnSave, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(ExportsOnSave, LeaveWhatAFreshGraphSaysOnceRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

INSTANTIATE_TEST_SUITE_P(EachWay, ExportsOnSave, testing::ValuesIn(kSaves),
                         [](const auto& run) { return run.param.name; });

/// A project, and what one save after the other makes of it.
class Barrel : public testing::Test {
protected:
    /// The files that a save of `hub.ts` resolves again, itself one of them; what the graph says
    /// then is what a fresh one does.
    std::uint64_t save(const std::string& text) {
        files_["hub.ts"] = text;
        const auto before = graph_.resolver().stats().files_resolved;
        test::feed(graph_, "hub.ts", text);
        graph_.settle();
        graph::CodeGraph fresh{parse::LanguageRegistry::builtin()};
        test::load(fresh, files_);
        EXPECT_EQ(graph_.dump_edges(), fresh.dump_edges()) << text;
        return graph_.resolver().stats().files_resolved - before;
    }

    void load(const std::string& hub) {
        files_["hub.ts"] = hub;
        test::load(graph_, files_);
    }

    bool calls(const std::string& target) const {
        return test::reference_edges(graph_).find("u.ts:go -calls[resolved]-> " + target + "\n") !=
               std::string::npos;
    }

private:
    std::map<std::string, std::string> files_{
        {"a.ts", kShown},
        {"u.ts", kUse},
        {"v.ts", "import { shut } from './hub';\nfunction end() { shut(); }\n"}};
    graph::CodeGraph graph_{parse::LanguageRegistry::builtin()};
};

const std::string kShut = "export function shut() {}\n";

// Whoever imports another name of the barrel asked for nothing that changed.
TEST_F(Barrel, WakesThoseThatImportTheNameAlone) {
    load(kStar + kShut + kShown);
    EXPECT_TRUE(calls("hub.ts:open"));
    EXPECT_EQ(save(kStar + kShut + kPrivate), 2U);
    EXPECT_TRUE(calls("a.ts:open"));
    EXPECT_EQ(save(kStar + kShut + kShown), 2U);
    EXPECT_TRUE(calls("hub.ts:open"));
}

// A private name that comes beside an `export *`, or goes, is an answer to nobody.
TEST_F(Barrel, APrivateNameThatComesChangesNothing) {
    load(kStar + kShut);
    EXPECT_TRUE(calls("a.ts:open"));
    (void)save(kStar + kShut + kPrivate);
    EXPECT_TRUE(calls("a.ts:open"));
    (void)save(kStar + kShut);
    EXPECT_TRUE(calls("a.ts:open"));
}

// `export default function open() {}` hands out the default of the module, and no `open`.
TEST_F(Barrel, ItsDefaultHasNoNameThere) {
    load(kStar + "export default function open() {}\n");
    EXPECT_TRUE(calls("a.ts:open"));
    (void)save(kStar + "@sealed\nexport default class open {}\n");
    EXPECT_TRUE(calls("a.ts:open"));
    (void)save(kStar + kShown + "export default open;\n");
    EXPECT_TRUE(calls("hub.ts:open"));
}

} // namespace
