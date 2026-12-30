// What TypeScript declares for every file: `declare global { interface Window { .. } }`, of which
// several files may write a part, and `window`, an object of it that no file declares. A member is
// certain where one part has it that says so of itself. A script without an import may be of
// another program, so what it alone declares is a guess.
#include "edge_cases.hpp"
#include "one_save.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;
using test::Save;

const std::string kStore = "export class Store { find(id: string) {} }\n"
                           "export class Other { find(id: string) {} }\n"
                           "export class App { store = new Store(); }\n";
const std::string kGlobals = "import { App, Store } from './store';\n"
                             "declare global {\n"
                             "  interface Window {\n"
                             "    h: { store: Store; app: InstanceType<typeof App> };\n"
                             "    twice: Store;\n"
                             "    ping(): void;\n"
                             "  }\n"
                             "  interface Alone { store: Store }\n"
                             "}\n"
                             "export const ready = true;\n";
const std::string kScript =
    "interface Window { sha: string; twice: any; script: { by: string } }\n";

const std::string kFind = "store.ts:Store.find";

class GlobalTypes : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(GlobalTypes, HaveTheMembersOfAllTheirParts) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase use(const char* what, const std::string& text, const std::string& to = kFind,
             const std::string& expected = "certain") {
    return {what,
            {{"store.ts", kStore},
             {"globals.ts", kGlobals},
             {"global.d.ts", kScript},
             {"use.ts", "import { Other } from './store';\n" + text}},
            "use.ts:run",
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Members, GlobalTypes,
    ::testing::Values(
        use("of an annotation", "export function run(w: Window) { w.h.store.find('1'); }\n"),
        use("of a type with one part", "export function run(a: Alone) { a.store.find('1'); }\n"),
        use("of window", "export function run() { window.h.store.find('1'); }\n"),
        use("of window taken apart",
            "const { h } = window;\nexport function run() { h.store.find('1'); }\n"),
        use("of a class in it",
            "const { h } = window;\nexport function run() { h.app.store.find('1'); }\n"),
        use("of a member's type", "export function run(h: Window['h']) { h.store.find('1'); }\n"),
        use("called", "export function run() { window.ping(); }\n", "globals.ts:Window.ping"),
        use("a key", "export function run() { const { ping } = window; }\n",
            "globals.ts:Window.ping"),
        use("beside a Window of the file",
            "interface Window { h: { store: Other } }\n"
            "export function run() { window.h.store.find('1'); }\n")));

/// `window.ping()`, where a file without an import declares a `window` of its own.
EdgeCase declared(const char* what, const std::string& as, const std::string& to,
                  const std::string& expected) {
    return {what,
            {{"store.ts", kStore},
             {"globals.ts", kGlobals},
             {"global.d.ts", "declare " + as + " window: { ping(): void };\n"},
             {"use.ts", "export function run() { window.ping(); }\n"}},
            "use.ts:run",
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfAWindowThatAScriptDeclares, GlobalTypes,
    ::testing::Values(
        declared("a const, and the global type", "const", "globals.ts:Window.ping", "none"),
        declared("a const, and its own", "const", "global.d.ts:window.ping", "candidate"),
        declared("a var, and the global type", "var", "globals.ts:Window.ping", "none"),
        declared("a var, and its own", "var", "global.d.ts:window.ping", "candidate")));

INSTANTIATE_TEST_SUITE_P(
    NothingIsSaid, GlobalTypes,
    ::testing::Values(
        use("of a Window of the file",
            "interface Window { h: { store: Other } }\n"
            "export function run(w: Window) { w.h.store.find('1'); }\n",
            kFind, "none"),
        use("of a member with two parts", "export function run() { window.twice.find('1'); }\n",
            kFind, "candidate"),
        use("of what a script declares", "export function run() { return window.sha; }\n",
            "global.d.ts:Window.sha", "candidate"),
        use("of a callback's window",
            "export function run(all: any[]) { all.some((window) => window.ping()); }\n",
            "globals.ts:Window.ping", "candidate"),
        use("of an imported window",
            "import { window } from 'vscode';\nexport function run() { window.ping(); }\n",
            "globals.ts:Window.ping", "none"),
        use("of an imported window taken apart",
            "import { window } from 'vscode';\n"
            "export function run() { const { ping } = window; }\n",
            "globals.ts:Window.ping", "none")));

/// `use` in packages/desk/src, where another package declares a type and a function for all files.
EdgeCase across(const char* what, std::map<std::string, std::string> configs,
                const std::string& use, const std::string& to, const std::string& expected) {
    configs.emplace("packages/till/src/globals.ts",
                    "declare global {\n  interface Mark { id: string; show(): void }\n"
                    "  interface Window { desk: { open(): void } }\n"
                    "  function boot(): void;\n}\nexport {};\n");
    configs.emplace("packages/desk/src/use.ts",
                    "export function run(mark: Mark) { " + use + " }\n");
    return {what, std::move(configs), "packages/desk/src/use.ts:run",
            "packages/till/src/globals.ts:" + to, expected};
}

const std::map<std::string, std::string> kTwoProjects = {{"packages/till/tsconfig.json", "{}"},
                                                         {"packages/desk/tsconfig.json", "{}"}};
const std::map<std::string, std::string> kTwoPackages = {{"packages/till/package.json", "{}"},
                                                         {"packages/desk/package.json", "{}"}};
const std::map<std::string, std::string> kOneProject = {{"tsconfig.json", "{}"}};
const std::map<std::string, std::string> kIncluded = {
    {"packages/till/tsconfig.json", "{}"},
    {"packages/desk/tsconfig.json", R"({"include": ["src", "../till/src/globals.ts"]})"}};

// `declare global` is of one program. Which files that takes the tsconfig says, and another
// project's may be the browser's `Mark` as well.
INSTANTIATE_TEST_SUITE_P(
    OfAnotherProject, GlobalTypes,
    ::testing::Values(
        across("a type of another project", kTwoProjects, "", "Mark", "candidate"),
        across("a member of it", kTwoProjects, "mark.show();", "Mark.show", "candidate"),
        across("of window", kTwoProjects, "window.desk;", "Window.desk", "candidate"),
        across("a function", kTwoProjects, "boot();", "boot", "candidate"),
        across("a type of another package", kTwoPackages, "", "Mark", "candidate"),
        across("a type of the project", kOneProject, "", "Mark", "certain"),
        across("a member of that", kOneProject, "mark.show();", "Mark.show", "certain"),
        across("of its window", kOneProject, "window.desk;", "Window.desk", "certain"),
        across("a function of the project", kOneProject, "boot();", "boot", "certain"),
        across("a file that the project includes", kIncluded, "", "Mark", "certain")));

class GlobalTypeSaves : public ::testing::TestWithParam<Save> {};

TEST_P(GlobalTypeSaves, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(GlobalTypeSaves, LeaveWhatAFreshGraphSaysOnceRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

/// `file` may be a new one.
Save save(std::string name, const std::string& file, const std::string& text) {
    return {.name = std::move(name),
            .before = {{"store.ts", kStore},
                       {"globals.ts", kGlobals},
                       {"global.d.ts", kScript},
                       {"use.ts", "const { h } = window;\n"
                                  "export function run(w: Window) {\n"
                                  "  h.store.find('1'); w.h.app.store.find('2'); window.ping();\n"
                                  "}\n"}},
            .written = {{file, text}}};
}

std::string changed(std::string text, std::string_view was, std::string_view now) {
    return text.replace(text.find(was), was.size(), now);
}

INSTANTIATE_TEST_SUITE_P(
    OfAnotherFile, GlobalTypeSaves,
    ::testing::Values(
        save("AMemberHasAnotherType", "globals.ts",
             changed(changed(kGlobals, "{ App, Store }", "{ App, Other, Store }"),
                     "h: { store: Store", "h: { store: Other")),
        save("ItIsNoLongerGlobal", "globals.ts",
             changed(kGlobals, "declare global", "namespace local")),
        save("AnotherPartHasTheMember", "global.d.ts",
             "interface Window { h: any; ping(): void }\n"),
        save("AScriptIsNowAModule", "global.d.ts", kScript + "export const here = 1;\n"),
        save("AFileDeclaresWindow", "shim.ts", "var window = { ping() {} };\n"),
        save("AScriptDeclaresWindow", "shim.d.ts", "declare const window: { ping(): void };\n")),
    [](const auto& each) { return each.param.name; });

} // namespace
