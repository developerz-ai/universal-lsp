// Names that half of a repository defines, `id` or `run`: past as many as are looked through,
// one more or one less is news only to those that say whose they mean
// (analysis/src/resolve/definition_readers.hpp). Random edits hold the answers to those of a
// fresh graph; the counts, that an edit does not resolve everyone who ever asked for an `id`.
#include "one_save.hpp"
#include "random_saves.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace ulsp::analysis;

/// More definitions of each of the names the files below have too than are looked through.
std::string crowd() {
    std::string out = "export const crowded = true;\n";
    for (int i = 0; i < 130; ++i) {
        const std::string n = std::to_string(i);
        out += "export class Crowd" + n +
               " {\n  id = 0;\n  name = '';\n  held = 0;\n  run() {}\n  get() {}\n}\n";
        out += "const lone" + n + " = {\n  state() {},\n  store() {},\n};\n"; // no class has them
    }
    return out;
}

/// `files` beside the crowd.
test::Project among(test::Project files) {
    files.emplace("crowd/a.ts", crowd());
    return files;
}

const std::string kItems = "export class Item {\n  run() {}\n}\n";
const std::string kDeps = "export interface Deps {\n  held: number;\n  run(): void;\n}\n";
/// JavaScript declares no field: what `this.held` is rests on who else may write one.
const std::string kHolder =
    "import { Item } from './item';\nclass Box {\n  constructor() {\n"
    "    this.held = new Item();\n  }\n  go() {\n    this.held.run();\n  }\n}\n";

// A row for each way an edit of a crowded name reaches a file that does not write it: who is
// told of the name for a reason of its own (definition_readers.cpp).
const std::vector<test::Save> kReached{
    {"ThroughTheScopeOfOneThatImportsIt",
     among({{"src/item.ts", kItems},
            {"src/give.ts", "import { Item } from './item';\nexport function get(): Item {\n"
                            "  return new Item();\n}\n"},
            {"src/held.ts", "import { get } from './give';\nexport const kept = get();\n"},
            {"src/far.ts", "import { kept } from './held';\nkept.run();\n"}}),
     {{"src/give.ts", "import { Item } from './item';\nexport function other(): Item {\n"
                      "  return new Item();\n}\n"}}},
    {"ThroughABarrelThatFindsAnotherFile",
     among({{"src/shape/index.ts", "export function run() {}\n"},
            {"src/late.ts", "export * from './shape';\n"},
            {"src/lately.ts", "import { run } from './late';\nrun();\n"}}),
     {{"src/shape.ts", "export function run() {}\n"}}},
    {"ThroughAScopeWhoseImportFindsAnotherFile",
     among({{"src/item.ts", kItems},
            {"src/shape/index.ts", "export function get() {}\n"},
            {"src/late.ts", "import { get } from './shape';\nexport const kept = get();\n"},
            {"src/lately.ts", "import { kept } from './late';\nkept.run();\n"}}),
     {{"src/shape.ts", "import { Item } from './item';\nexport function get(): Item {\n"
                       "  return new Item();\n}\n"}}},
    {"ThroughABarrelOfTheSameSave",
     among({{"src/item.ts", kItems},
            {"src/late.ts", "export const nothing = 1;\n"},
            {"src/lately.ts", "import { run } from './late';\nrun();\n"}}),
     {{"src/late.ts", "export * from './item';\n"},
      {"src/item.ts", kItems + "export function run() {}\n"}}},
    {"ByAnImport",
     among({{"src/item.ts", kItems}, {"src/use.ts", "import { run } from './item';\nrun();\n"}}),
     {{"src/item.ts", kItems + "export function run() {}\n"}}},
    {"ThroughTheTypeOfOneThatImportsABarrel",
     among({{"src/item.ts", kItems},
            {"src/index.ts", "export * from './nowhere';\n"},
            {"src/held.ts", "import { Item } from './index';\nexport const kept: Item = make();\n"},
            {"src/far.ts", "import { kept } from './held';\nkept.run();\n"}}),
     {{"src/index.ts", "export * from './nowhere';\nexport { Item } from './item';\n"}}},
    {"ByAStatementOfABarrel",
     among({{"src/item.ts", kItems + "export function run() {}\n"},
            {"src/index.ts", "export * from './nowhere';\n"},
            {"src/use.ts", "import { run } from './index';\nrun();\n"}}),
     {{"src/index.ts", "export * from './nowhere';\nexport * from './item';\n"}}},
    {"ByTheClassItIsIn",
     among({{"src/item.ts", kItems},
            {"src/use.ts", "import { Item } from './item';\nnew Item().get();\n"}}),
     {{"src/item.ts", "export class Item {\n  run() {}\n  get() {}\n}\n"}}},
    {"ByNameAloneWhenItIsRare",
     among({{"src/use.ts", "function f(p: any) {\n  p.rare();\n}\n"}}),
     {{"src/new.ts", "export class Rare {\n  rare() {}\n}\n"}}},
    // `this.held` is an Item for as long as nobody else gives it another one.
    {"AsWhatAnotherWrites",
     among({{"src/item.ts", kItems}, {"src/box.js", kHolder}}),
     {{"src/new.ts", "function g(b: any) {\n  b.held = 1;\n}\n"}}},
    {"AsAMemberOfAClassThatMayBeTheSame",
     among({{"src/item.ts", kItems},
            {"src/box.js", kHolder},
            {"src/more.ts", "class More {\n  held() {}\n}\n"}}),
     {{"src/new.ts", "const Alias = Object;\nexport class Odd extends Alias {\n  held() {}\n"
                     "}\n"}}},
    {"AsTheFirstValueCalledLikeABase",
     among({{"src/item.ts", kItems},
            {"src/box.js", "import { Item } from './item';\nclass Box extends Base {\n"
                           "  constructor() {\n    this.held = new Item();\n  }\n  go() {\n"
                           "    this.held.run();\n  }\n}\n"}}),
     {{"src/new.ts", "import './item';\nconst Base = Object;\n"}}},
    {"UnderANameThatIsAlsoANamespace",
     among({{"src/box.ts", "export namespace depot {\n  export const a = run();\n}\n"}}),
     {{"src/new.ts", "export function depot() {\n  function run() {}\n}\n"}}},
    {"ByTheLastNameOfAChain",
     among({{"src/use.ts", "function f(p: any) {\n  p.depot.run();\n}\n"}}),
     {{"src/new.ts", "export const depot = { run() {} };\n"}}},
    // What an object is written for is named in the file of the function that takes it.
    {"ByWhatAParameterTakesInAScopeWhoseImportMoves",
     among({{"src/deps.ts", kDeps},
            {"src/other.ts", kDeps},
            {"src/give.ts", "import { Deps } from './deps';\n"
                            "export function boot(name: string, deps: Deps) {}\n"},
            {"src/use.ts", "import { boot } from './give';\nboot('', { held: 1, run() {} });\n"}}),
     {{"src/give.ts", "import { Deps } from './other';\n"
                      "export function boot(name: string, deps: Deps) {}\n"}}},
    {"ThroughAModuleHandedOnWhole",
     among({{"src/item.ts", kItems},
            {"src/all.ts", "export * as api from './item';\n"},
            {"src/use.ts", "import { api } from './all';\napi.run();\n"}}),
     {{"src/item.ts", kItems + "export function run() {}\n"}}},
    {"ThroughAModuleHandedOnByAnother",
     among({{"src/item.ts", kItems},
            {"src/all.ts", "export * as api from './item';\n"},
            {"src/index.ts", "export * from './all';\n"},
            {"src/use.ts", "import * as all from './index';\nall.api.run();\n"}}),
     {{"src/item.ts", kItems + "export function run() {}\n"}}},
    {"ThroughAValueThatIsAModule",
     among({{"src/item.ts", kItems},
            {"src/held.ts", "export const api = await import('./item');\n"},
            {"src/use.ts", "import { api } from './held';\napi.run();\n"}}),
     {{"src/item.ts", kItems + "export function run() {}\n"}}},
    {"ThroughAValueThatIsAModuleWhichIsAnotherFileNow",
     among({{"src/shape/index.ts", "export function run() {}\n"},
            {"src/held.ts", "export const api = await import('./shape');\n"},
            {"src/use.ts", "import { api } from './held';\napi.run();\n"}}),
     {{"src/shape.ts", "export function run() {}\n"}}},
    {"AsAKeyOfWhatIsTakenApart",
     among({{"src/deps.ts", "export interface Deps {\n  held: number;\n}\n"
                            "export function make(): Deps {\n  throw 0;\n}\n"},
            {"src/use.ts", "import { make } from './deps';\nconst { run } = make();\nrun();\n"}}),
     {{"src/deps.ts", "export interface Deps {\n  held: number;\n  run(): void;\n}\n"
                      "export function make(): Deps {\n  throw 0;\n}\n"}}},
    {"AsAMethodOfALiteralWrittenForIt",
     among({{"src/deps.ts", "export interface Deps {\n  held: number;\n}\n"
                            "export function boot(name: string, deps: Deps) {}\n"},
            {"src/use.ts", "import { boot } from './deps';\nboot('', { held: 1, run() {} });\n"}}),
     {{"src/deps.ts", "export interface Deps {\n  held: number;\n  run(): void;\n}\n"
                      "export function boot(name: string, deps: Deps) {}\n"}}},
    // A hint says the place of such a type, and not whose it is.
    {"AsAMemberOfATypeWrittenInPlace",
     among({{"src/item.ts", kItems + "export class Also {\n  run() {}\n}\n"},
            {"src/give.ts", "import { Also, Item } from './item';\n"
                            "function make(): { id: number; held: Item } {\n  throw 0;\n}\n"
                            "export const kept = make();\n"},
            {"src/use.ts", "import { kept } from './give';\nkept.held.run();\n"}}),
     {{"src/give.ts", "import { Also, Item } from './item';\n"
                      "function make(): { id: number; held: Also } {\n  throw 0;\n}\n"
                      "export const kept = make();\n"}}},
    // Which of two a name means is one of these alone while no other `Item` may have it too.
    {"AsASecondPlaceOfTheClassAround",
     among({{"src/item.ts", "function run(n: number): void;\nfunction run(s: string): void;\n"
                            "function run(a: any) {}\nexport class Lone {\n  go() {\n"
                            "    run(1);\n  }\n}\n"}}),
     {{"src/new.ts", "export class Lone {}\n"}}},
};

class CrowdedNamesReached : public testing::TestWithParam<test::Save> {};

TEST_P(CrowdedNamesReached, LeavesWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(CrowdedNamesReached, LeavesWhatAFreshGraphSaysOnceRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

INSTANTIATE_TEST_SUITE_P(Saves, CrowdedNamesReached, testing::ValuesIn(kReached),
                         [](const auto& save) { return save.param.name; });

// Of a class without a name (`?`) a member of any class may be the member. No type of an
// ECMAScript file rests on one, so a member there is news only to those that asked for its class.
TEST(ClassWithoutAName, NoTypeOfAnEcmaScriptFileRestsOnIt) {
    const std::string held =
        "class {\n  constructor() {\n    this.held = new Item();\n  }\n  go() {\n"
        "    const at = this.held;\n    at.run();\n    return at;\n  }\n}";
    for (const std::string& text :
         {"export default " + held, "module.exports = " + held, "use(" + held + ")",
          "const box = new (" + held + ")();\nbox.go().run()",
          "function make() {\n  return " + held + ";\n}\nnew (make())().go().run()"}) {
        const auto facts = test::extract("javascript", "class Item { run() {} }\n" + text + ";\n");
        for (const auto* hints : {&facts.refs.receiver_type, &facts.defs.type}) {
            for (const auto hint : *hints) {
                EXPECT_FALSE(facts.str(hint).starts_with("held:?")) << text;
            }
        }
    }
}

/// Every way there is to a member or an export, each to one of a crowded name.
test::Project project() {
    return {
        {"crowd/a.ts", crowd()},
        {"crowd/b.ts", "export class Few {\n  id = 0;\n  name = '';\n  run() {}\n  get() {}\n}\n"},
        {"src/item.ts", "export class Item {\n  id = 1;\n  name = 'a';\n  run(): Item {\n"
                        "    return this;\n  }\n}\nexport const state = { id: 1, get() {} };\n"
                        "export function run() {}\n"},
        {"src/other.ts", "export class Item {\n  id = 2;\n  get() {}\n  run() {}\n}\n"
                         "export const state = { name: 1 };\nexport function run() {}\n"},
        {"src/store.ts", "import { Item, state } from './item';\nexport class Store {\n"
                         "  held: Item;\n  get(): Item {\n    return this.held;\n  }\n"
                         "  run() {\n    return state.id;\n  }\n}\n"
                         "export const store = { run() {}, id: 3 };\n"},
        {"src/index.ts", "export * from './item';\nexport { Store as Shop } from './store';\n"
                         "import { store } from './store';\nexport { store as state2 };\n"},
        {"src/deep/index.ts", "export { run, state } from '..';\nexport * from '../index';\n"},
        {"src/use.ts", "import { Shop, run, state, state2 } from './index';\n"
                       "export function go(shop: Shop) {\n  shop.get().run();\n  shop.held.id;\n"
                       "  run();\n  state.id;\n  state.get();\n  state2.run();\n}\n"},
        {"src/deep/use.ts", "import { run, state, Item } from '.';\nrun();\nstate.get();\n"
                            "new Item().run().name;\n"},
        {"src/space.ts", "import * as api from './item';\nimport * as all from './index';\n"
                         "api.run();\napi.state.id;\nnew api.Item().id;\nall.state.get();\n"},
        {"src/typed.ts", "import { Store } from './store';\nimport { Item } from './item';\n"
                         "const s = new Store();\ns.run();\ns.get().name;\ns.held.run();\n"
                         "function give(): Item {\n  return s.get();\n}\ngive().id;\n"
                         "export function made() {\n  return new Store();\n}\n"},
        {"src/far.ts", "import { made } from './typed';\nmade().run();\nmade().held.id;\n"},
        {"src/sub.ts", "import { Item } from './item';\nexport class Sub extends Item {\n"
                       "  id = 2;\n  run(): Item {\n    this.name;\n    return super.run();\n"
                       "  }\n}\nnew Sub().run().id;\n"},
        {"src/alias.ts", "import { state as s0, run as r0 } from './item';\n"
                         "import { Store } from './store';\ns0.id;\nr0();\nconst Alias = Store;\n"
                         "export class Odd extends Alias {\n  id = 1;\n  run() {}\n}\n"
                         "new Odd().get();\n"},
        {"src/chain.ts", "function f(p: any) {\n  p.store.run();\n  p.item.id;\n  p.run();\n"
                         "  p.state.get();\n  p.id;\n}\n"},
        {"src/written.ts", "import { Store } from './store';\nclass Box {\n  held = new Store();\n"
                           "  go() {\n    this.held.run();\n    this.held.held.id;\n  }\n}\n"
                           "function g(b: any) {\n  b.name = 1;\n  b.id = 2;\n}\n"},
        {"src/writes.ts", "function h(b: any) {\n  b.id = 3;\n  b.name = 2;\n  b.get = 1;\n}\n"},
        {"src/placed.ts",
         "import { Item } from './item';\nexport function make(): { held: Item; id: "
         "number } {\n  throw 0;\n}\nexport const kept = make();\n"
         "export type Held = { store: { held: Item } };\n"},
        {"src/takes.ts", "import { kept, make, type Held } from './placed';\n"
                         "const { held } = kept;\nheld.run();\nmake().held.run();\n"
                         "export function give(by: Held) {\n  by.store.held.get();\n}\n"},
        {"src/twin.ts", "export namespace store {\n  export function run() {}\n  run();\n}\n"
                        "store.run();\n"},
        {"src/script.ts", "const state = 1;\nfunction run() {}\nrun();\nstate;\n"},
        {"src/plain.ts", "run();\nstate;\nstate.id;\nstore.run();\n"},
    };
}

/// The same, and modules that a file hands on whole. Through them others may look for any name, so
/// an edit of a crowded one concerns whoever asked for it.
test::Project project_of_whole_modules() {
    auto files = project();
    files.insert({
        {"src/whole.ts", "import { Item } from './item';\nexport * as api from './other';\n"
                         "export const loaded = await import('./item');\n"
                         "export function each(then: (item: Item) => void) {}\n"
                         "export interface Deps {\n  get(): Item;\n  held: Item;\n"
                         "  run: (item: Item) => void;\n}\n"
                         "export function deps(): Deps {\n  throw 0;\n}\n"},
        {"src/wholly.ts", "import { api, loaded, each, deps, type Deps } from './whole';\n"
                          "import * as all from './whole';\nall.api.run();\n"
                          "new all.api.Item().get();\n"
                          "api.run();\nnew api.Item().get();\nloaded.run();\n"
                          "loaded.state.get();\nnew loaded.Item().run().id;\n"
                          "each((item) => item.run());\nconst { get, held } = deps();\n"
                          "get().id;\nheld.run();\n"
                          "const own: Deps = { get, held, run(item) {\n  item.run();\n} };\n"},
    });
    return files;
}

using SeedStart = std::tuple<std::uint32_t, std::string>;

class CrowdedNames : public testing::TestWithParam<SeedStart> {};

TEST_P(CrowdedNames, LeaveWhatAFreshGraphSays) {
    const auto& [seed, start] = GetParam();
    test::RandomSaves saves(seed % 2 == 0 ? project() : project_of_whole_modules(), seed,
                            start == "restored" ? test::Start::restored : test::Start::extracted);
    for (int edit = 0; edit < 30; ++edit) {
        // Sometimes several files at once: who imports one of them may be another of them.
        ASSERT_EQ(saves.step(edit % 4 == 3 ? 3 : 1), "") << "seed " << seed << ", edit " << edit;
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, CrowdedNames,
                         testing::Combine(testing::Values(1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U,
                                                          11U, 12U),
                                          testing::Values("extracted", "restored")),
                         [](const auto& run) {
                             return "seed" + std::to_string(std::get<0>(run.param)) + "_" +
                                    std::get<1>(run.param);
                         });

/// The files that resolve again when `path` becomes `text`.
std::set<std::string> resolved_for(const std::string& path, const std::string& text,
                                   const test::Project& files = project()) {
    graph::CodeGraph graph(parse::LanguageRegistry::builtin());
    test::ExtractedFiles extracted;
    test::load(graph, files, extracted);
    test::feed(graph, path, text, extracted);
    std::set<std::string> out;
    for (const auto file : graph.settle()) {
        out.emplace(graph.resolver().path(file));
    }
    return out;
}

using Paths = std::set<std::string>;

TEST(CrowdedNamesCost, ANewTypeWithAnIdIsNewsToNobody) {
    EXPECT_EQ(resolved_for("src/row.ts", "export type Row = { id: string; name: string };\n"
                                         "export class Rows {\n  run() {}\n  get() {}\n}\n"),
              (Paths{"src/row.ts"}));
}

TEST(CrowdedNamesCost, AVariableOfABodyIsNewsToNobody) {
    const auto text = project().at("src/far.ts");
    EXPECT_EQ(resolved_for("src/far.ts", text + "function later() {\n  const state = 1;\n"
                                                "  const id = 2;\n  return state + id;\n}\n"
                                                "const store = 1;\n"),
              (Paths{"src/far.ts"}));
}

// A barrel hands on what others define: one more of them is no news of the rest.
TEST(CrowdedNamesCost, AStatementOfABarrelIsNewsOfItsOwnNamesAlone) {
    auto files = project();
    files["src/extra.ts"] = "export function extra() {}\n";
    files["src/asks.ts"] = "import { extra, run } from './index';\nextra();\nrun();\n";
    const auto again = resolved_for("src/index.ts",
                                    files.at("src/index.ts") + "export * from './extra';\n", files);
    EXPECT_EQ(again, (Paths{"src/asks.ts", "src/index.ts"}));
}

TEST(CrowdedNamesCost, AMemberIsNewsToThoseWhoAskedForItsClass) {
    const auto text = project().at("src/other.ts");
    EXPECT_EQ(resolved_for("crowd/b.ts", "export class Few {\n  id = 0;\n  run() {}\n}\n"),
              (Paths{"crowd/b.ts"}));
    // Of an `Item` it is news to whoever asked for one, whichever they meant.
    const auto again = resolved_for("src/other.ts", "export class Item {\n  id = 2;\n}\n");
    EXPECT_TRUE(again.contains("src/typed.ts"));
    EXPECT_FALSE(again.contains("src/chain.ts"));
    EXPECT_FALSE(again.contains("src/writes.ts"));
}

} // namespace
