// `rename` of a TypeScript or JavaScript file: each import that led to it leads to it still, in the
// spelling it had. An agent's `git mv` and the text search after it cost a dozen calls, and missed
// the alias and the component.
#include "moved_files.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::test::MovedFiles;
using EngineMcpMoveScript = ulsp::test::MovedFilesTest;

constexpr auto kUtil = "export function open() { return 1 }\n";

const MovedFiles kCases[] = {
    {.test = "EveryFormOfAnImport",
     .from = "src/util.ts",
     .to = "src/lib/tools.ts",
     .files = {{"src/util.ts",
                "import { main } from './main'\nexport function open() { return 1 }\n"},
               {"src/main.ts", "import { open } from './util'\n"
                               "import type { X } from \"./util\"\n"
                               "import './util'\n"
                               "import old = require('./util')\n"
                               "export * from './util'\n"
                               "export { open as shut } from './util'\n"
                               "type T = import('./util').X\n"
                               "const late = await import('./util')\n"
                               "import('./util').then((m) => m.open())\n"},
               {"src/deep/a.js", "const a = require('../util'), b = require('../main')\n"}},
     .after = {{"src/lib/tools.ts",
                "import { main } from '../main'\nexport function open() { return 1 }\n"},
               {"src/main.ts", "import { open } from './lib/tools'\n"
                               "import type { X } from \"./lib/tools\"\n"
                               "import './lib/tools'\n"
                               "import old = require('./lib/tools')\n"
                               "export * from './lib/tools'\n"
                               "export { open as shut } from './lib/tools'\n"
                               "type T = import('./lib/tools').X\n"
                               "const late = await import('./lib/tools')\n"
                               "import('./lib/tools').then((m) => m.open())\n"},
               {"src/deep/a.js", "const a = require('../lib/tools'), b = require('../main')\n"}}},
    {.test = "AnExtensionStaysWhatItWas",
     .from = "src/util.ts",
     .to = "src/lib/util.ts",
     .files = {{"src/util.ts", kUtil},
               {"src/a.ts", "import { open } from './util.js'\n"},
               {"src/b.ts", "import { open } from './util.ts'\n"},
               {"src/c.ts", "import { open } from './util'\n"}},
     .after = {{"src/a.ts", "import { open } from './lib/util.js'\n"},
               {"src/b.ts", "import { open } from './lib/util.ts'\n"},
               {"src/c.ts", "import { open } from './lib/util'\n"}}},
    // TypeScript takes the source before any till.d.ts beside it: that is of a build, or of
    // something else.
    {.test = "ADeclarationFileBesideASourceStays",
     .from = "src/util.ts",
     .to = "src/lib/util.ts",
     .files = {{"src/util.ts", kUtil},
               {"src/util.d.ts", "export declare function open(): number\n"},
               {"src/a.ts", "import { open } from './util'\n"}},
     .after = {{"src/a.ts", "import { open } from './lib/util'\n"}}},
    {.test = "ANewEndingIsWrittenWhereItHasToBe",
     .from = "src/util.ts",
     .to = "src/util.mts",
     .files = {{"src/util.ts", kUtil},
               {"src/a.ts", "import { open } from './util.js'\n"},
               {"src/c.ts", "import { open } from './util'\n"}},
     .after = {{"src/a.ts", "import { open } from './util.mjs'\n"},
               {"src/c.ts", "import { open } from './util.mjs'\n"}},
     .back = false},
    {.test = "TheIndexOfADirectory",
     .from = "src/till/index.ts",
     .to = "src/shop/index.ts",
     .files = {{"src/till/index.ts", "export * from './open'\n"},
               {"src/till/open.ts", "import { all } from '.'\nexport const open = 1\n"},
               {"src/main.ts", "import { open } from './till'\n"},
               {"src/deep/a.ts", "import { open } from '../till/index'\n"}},
     .after = {{"src/shop/index.ts", "export * from '../till/open'\n"},
               {"src/till/open.ts", "import { all } from '../shop'\nexport const open = 1\n"},
               {"src/main.ts", "import { open } from './shop'\n"},
               {"src/deep/a.ts", "import { open } from '../shop/index'\n"}},
     .back = false}, // `../till` is as good as `.`
    // `./till/`, `.` and `..` are the directory, whatever file is beside it.
    {.test = "ADirectoryBesideAFileOfItsName",
     .from = "src/till/index.ts",
     .to = "src/shop/index.ts",
     .files = {{"src/till.ts", "export const file = 1\n"},
               {"src/till/index.ts", kUtil},
               {"src/till/a.ts", "export * from '.'\nexport * from './'\n"},
               {"src/till/deep/b.ts", "export * from '..'\nexport * from '../'\n"},
               {"src/main.ts", "import { open } from './till/'\nimport { file } from './till'\n"}},
     .after = {{"src/till/a.ts", "export * from '../shop'\nexport * from '../shop'\n"},
               {"src/till/deep/b.ts", "export * from '../../shop'\nexport * from '../../shop'\n"},
               {"src/main.ts", "import { open } from './shop'\nimport { file } from './till'\n"}},
     .back = false},
    {.test = "AFileBesideADirectoryOfItsName",
     .from = "src/till.ts",
     .to = "src/desk.ts",
     .files = {{"src/till.ts", "export const file = 1\n"},
               {"src/till/index.ts", kUtil},
               {"src/main.ts", "import { open } from './till/'\nimport { file } from './till'\n"}},
     .after = {{"src/main.ts", "import { open } from './till/'\nimport { file } from './desk'\n"}}},
    // The ordinary form of a lazy page in a project of webpack.
    {.test = "ACommentBeforeThePath",
     .from = "src/till.ts",
     .to = "src/desk/till.ts",
     .files = {{"src/till.ts", kUtil},
               {"src/a.ts", "const a = () => import(/* webpackChunkName: \"till\" */ './till')\n"
                            "const b = await import(\n  // @ts-ignore\n  './till'\n)\n"},
               {"src/b.js",
                "const { open } = require(/* c */ './till')\nrequire(/* c */ './till')\n"},
               {"src/c.tsx", "const { open } = await import(/* a */ /* b */ './till')\n"}},
     .after = {{"src/a.ts",
                "const a = () => import(/* webpackChunkName: \"till\" */ './desk/till')\n"
                "const b = await import(\n  // @ts-ignore\n  './desk/till'\n)\n"},
               {"src/b.js", "const { open } = require(/* c */ './desk/till')\n"
                            "require(/* c */ './desk/till')\n"},
               {"src/c.tsx", "const { open } = await import(/* a */ /* b */ './desk/till')\n"}}},
    {.test = "AFileThatBecomesAnIndex",
     .from = "src/till.ts",
     .to = "src/till/index.ts",
     .files = {{"src/till.ts", "import { log } from './log'\nexport const open = log\n"},
               {"src/log.ts", "export const log = 1\n"},
               {"src/a.ts", "import { open } from './till'\n"},
               // Our resolver takes this for the directory too. No compiler does.
               {"src/b.ts", "import { open } from './till.js'\n"}},
     .after = {{"src/till/index.ts", "import { log } from '../log'\nexport const open = log\n"},
               {"src/b.ts", "import { open } from './till/index.js'\n"}}},
    {.test = "AnAliasStaysAnAliasWhereOneFits",
     .from = "src/app/util.ts",
     .to = "src/app/lib/util.ts",
     .files = {{"tsconfig.json",
                R"({"compilerOptions":{"paths":{"@app/*":["./src/app/*"],"~/*":["./src/*"]}}})"},
               {"src/app/util.ts", kUtil},
               {"src/a.ts", "import { open } from '@app/util'\n"},
               {"src/b.ts", "import { open } from '~/app/util'\n"}},
     .after = {{"src/a.ts", "import { open } from '@app/lib/util'\n"},
               {"src/b.ts", "import { open } from '~/app/lib/util'\n"}}},
    {.test = "AnAliasThatFitsNoMoreGivesWayToOneThatDoes",
     .from = "src/app/util.ts",
     .to = "src/lib/util.ts",
     .files = {{"tsconfig.json",
                R"({"compilerOptions":{"paths":{"@app/*":["./src/app/*"],"~/*":["./src/*"]}}})"},
               {"src/app/util.ts", kUtil},
               {"src/a.ts", "import { open } from '@app/util'\n"}},
     .after = {{"src/a.ts", "import { open } from '~/lib/util'\n"}},
     .back = false},
    {.test = "OrToAPath",
     .from = "src/app/util.ts",
     .to = "lib/util.ts",
     .files = {{"tsconfig.json", R"({"compilerOptions":{"paths":{"@app/*":["./src/app/*"]}}})"},
               {"src/app/util.ts", kUtil},
               {"src/a.ts", "import { open } from '@app/util'\n"}},
     .after = {{"src/a.ts", "import { open } from '../lib/util'\n"}},
     .back = false},
    {.test = "APackageOfTheWorkspaceIsNamedByItsExports",
     .from = "packages/ui/src/button.ts",
     .to = "packages/ui/src/press.ts",
     .files = {{"packages/ui/package.json",
                R"({"name":"@acme/ui","exports":{"./*":"./dist/*.js"}})"},
               {"packages/ui/src/button.ts", kUtil},
               {"packages/web/package.json", R"({"name":"@acme/web"})"},
               {"packages/web/src/a.ts", "import { open } from '@acme/ui/button'\n"}},
     .after = {{"packages/web/src/a.ts", "import { open } from '@acme/ui/press'\n"}}},
    {.test = "ComponentsAndPages",
     .from = "src/util.ts",
     .to = "src/lib/util.ts",
     .files = {{"src/util.ts", kUtil},
               {"src/App.vue", "<script setup lang=\"ts\">\nimport { open } from './util'\n"
                               "import { open as shut } from './util.js'\nopen()\n</script>\n"
                               "<template><p/></template>\n"},
               {"src/App.svelte", "<script>\nimport { open } from './util'\nopen()\n</script>\n"},
               {"src/index.astro", "---\nimport { open } from './util'\nopen()\n---\n<div/>\n"}},
     .after = {{"src/App.vue", "<script setup lang=\"ts\">\nimport { open } from './lib/util'\n"
                               "import { open as shut } from './lib/util.js'\nopen()\n</script>\n"
                               "<template><p/></template>\n"},
               {"src/App.svelte",
                "<script>\nimport { open } from './lib/util'\nopen()\n</script>\n"},
               {"src/index.astro",
                "---\nimport { open } from './lib/util'\nopen()\n---\n<div/>\n"}}},
    {.test = "AComponentItself",
     .from = "src/App.vue",
     .to = "src/views/Home.vue",
     .files = {{"src/util.ts", kUtil},
               {"src/App.vue", "<script>\nimport { open } from './util'\nopen()\n</script>\n"},
               {"src/main.ts", "import App from './App.vue'\n"}},
     .after = {{"src/views/Home.vue",
                "<script>\nimport { open } from '../util'\nopen()\n</script>\n"},
               {"src/main.ts", "import App from './views/Home.vue'\n"}}},
    // What no index knows is a place all the same.
    {.test = "WhatAMovedFileImportsAndNobodyIndexed",
     .from = "src/page.ts",
     .to = "src/views/page.ts",
     .files = {{"src/page.ts", "import logo from './logo.svg'\nimport url from './work?url'\n"
                               "import gen from './gen/types'\nimport fs from 'node:fs'\n"
                               "import react from 'react'\n"},
               {"src/work.ts", kUtil}},
     .after = {{"src/views/page.ts",
                "import logo from '../logo.svg'\nimport url from '../work?url'\n"
                "import gen from '../gen/types'\nimport fs from 'node:fs'\n"
                "import react from 'react'\n"}}},
    // As many dots lead out of the workspace from there.
    {.test = "WhatAFileThatGoesUpImportsAndNobodyIndexed",
     .from = "web/app/page.ts",
     .to = "web/page.ts",
     .files = {{"web/app/page.ts", "import '../../generated';\n"}},
     .after = {{"web/page.ts", "import '../generated';\n"}}},
    {.test = "AFileThatWouldTakeTheImportsOfAnother",
     .from = "src/old.ts",
     .to = "src/util.ts",
     .files = {{"src/old.ts", kUtil},
               {"src/util/index.ts", "export const shut = 1\n"},
               {"src/a.ts", "import { shut } from './util'\nimport { open } from './old'\n"}},
     .after = {{"src/a.ts",
                "import { shut } from './util/index'\nimport { open } from './util'\n"}},
     .back = false},
    // Node looks for no ending: what an alias said without one has it as a path.
    {.test = "ABareNameThatBecomesAPathForNode",
     .from = "src/app/till.ts",
     .to = "src/lib/desk.ts",
     .files = {{"package.json", R"({"name":"acme","type":"module",)"
                                R"("imports":{"#app/*":"./src/app/*.js"}})"},
               {"tsconfig.json", R"({"compilerOptions":{"moduleResolution":"nodenext"}})"},
               {"src/app/till.ts", kUtil},
               {"src/main.ts", "import { open } from '#app/till'\n"}},
     .after = {{"src/main.ts", "import { open } from './lib/desk.js'\n"}},
     .back = false},
    {.test = "ABareNameThatBecomesAPathAsItsNeighboursAre",
     .from = "src/app/till.js",
     .to = "src/lib/desk.js",
     .files = {{"package.json", R"({"name":"acme","type":"module",)"
                                R"("imports":{"#app/*":"./src/app/*.js"}})"},
               {"src/app/till.js", kUtil},
               {"src/log.js", kUtil},
               {"src/main.js", "import { open } from '#app/till'\nimport './log.js'\n"}},
     .after = {{"src/main.js", "import { open } from './lib/desk.js'\nimport './log.js'\n"}},
     .back = false},
    {.test = "ADirectoryWithAllThatIsInIt",
     .from = "src/till",
     .to = "src/shop/till",
     .files = {{"src/till/index.ts", "export * from './open'\n"},
               {"src/till/open.ts", "import { log } from '../log'\nimport art from './art.bin'\n"},
               {"src/till/art.bin", "not indexed"},
               {"src/log.ts", "import { open } from './till/open'\nexport const log = 1\n"},
               {"src/main.ts",
                "import { open } from './till'\nimport art from './till/art.bin'\n"}},
     .after = {{"src/shop/till/open.ts",
                "import { log } from '../../log'\nimport art from './art.bin'\n"},
               {"src/log.ts", "import { open } from './shop/till/open'\nexport const log = 1\n"},
               {"src/main.ts",
                "import { open } from './shop/till'\nimport art from './shop/till/art.bin'\n"}}},
    {.test = "WhatIsNoImportIsToldAndLeft",
     .from = "src/util.ts",
     .to = "src/lib/util.ts",
     .files = {{"src/util.ts", kUtil},
               {"src/a.test.ts", "import { open } from './util'\n"
                                 "jest.mock('./util', () => ({ open: 1 }))\n"},
               {"docs/use.md", "Read `src/util.ts` first. The utility is small.\n"},
               {"package.json", "{\"main\": \"./src/util.ts\"}\n"}},
     .after = {{"src/a.test.ts", "import { open } from './lib/util'\n"
                                 "jest.mock('./util', () => ({ open: 1 }))\n"}},
     .told = {"written elsewhere, by no import, and not changed (3):\n",
              "- src/a.test.ts:2  jest.mock('./util', () => ({ open: 1 }))\n",
              "- docs/use.md:1  Read `src/util.ts` first. The utility is small.\n",
              "- package.json:1  {\"main\": \"./src/util.ts\"}\n"}},
};

TEST_P(EngineMcpMoveScript, EveryImportFollowsTheFile) {
    moves_there_and_back(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Cases, EngineMcpMoveScript, ::testing::ValuesIn(kCases),
                         [](const auto& c) { return c.param.test; });

} // namespace
