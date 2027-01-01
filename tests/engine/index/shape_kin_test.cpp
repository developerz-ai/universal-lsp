// `run(new Job())` where a Runs is wanted: TypeScript, and a Protocol of Python, go by what a class
// has. No edge ties the two methods, and with one of them renamed the program does not hold, so a
// rename asks about the other one.
#include "engine/index/name_family.hpp"
#include "name_uses_fixture.hpp"

#include <ostream>
#include <set>
#include <string>

namespace ulsp::test {
namespace {

struct Fit {
    std::string what;
    Files files;
    std::string of;
    std::set<std::string> asked;

    friend void PrintTo(const Fit& c, std::ostream* out) { *out << c.what; }
};

class ShapeKin : public NameUses, public testing::WithParamInterface<Fit> {};

TEST_P(ShapeKin, IsAskedAboutByARename) {
    const auto& row = GetParam();
    load(row.files);
    const indexer::NameScan scan{.root = repo(), .again = true};
    const auto family = indexer::name_family(*snap_, node(row.of), scan);
    std::set<std::string> asked;
    for (const auto& use : indexer::family_uses(*snap_, family, scan).unexplained) {
        asked.insert(at(use.file, use.line));
    }
    EXPECT_EQ(asked, row.asked);
}

const std::string kRuns = "export interface Runs { run(): number }\n"
                          "export function go(r: Runs) { return r.run(); }\n";
const std::string kProtocol = "from typing import Protocol\n\n\nclass Runs(Protocol):\n"
                              "    def run(self) -> int: ...\n\n\n"
                              "def go(r: Runs) -> int:\n    return r.run()\n";

INSTANTIATE_TEST_SUITE_P(
    BothWays, ShapeKin,
    testing::Values(
        Fit{"the interface, of the class",
            {{"a.ts", kRuns}, {"b.ts", "export class Job {\n  run() { return 1; }\n}\n"}},
            "Job.run",
            {"a.ts:1"}},
        Fit{"the class, of the interface",
            {{"a.ts", kRuns}, {"b.ts", "export class Job {\n  run() { return 1; }\n}\n"}},
            "Runs.run",
            {"b.ts:2"}},
        Fit{"the type, of the class",
            {{"a.ts", "export type Runs = { run(): number };\n"
                      "export function go(r: Runs) { return r.run(); }\n"},
             {"b.ts", "export class Job {\n  run() { return 1; }\n}\n"}},
            "Job.run",
            {"a.ts:1"}},
        Fit{"the Protocol, of the class",
            {{"a.py", kProtocol}, {"b.py", "class Job:\n    def run(self):\n        return 1\n"}},
            "Job.run",
            {"a.py:5"}},
        Fit{"the class, of the Protocol",
            {{"a.py", kProtocol}, {"b.py", "class Job:\n    def run(self):\n        return 1\n"}},
            "Runs.run",
            {"b.py:2"}},
        // The class need not have it, and has it: by another name it is no longer called.
        Fit{"the hook that may be missing, of the class",
            {{"a.ts", "export interface Hooks { run?(): number; stop?(): void }\n"
                      "export function go(h: Hooks) { return h.run?.(); }\n"},
             {"b.ts", "export class Job {\n  run() { return 1; }\n}\n"}},
            "Job.run",
            {"a.ts:1"}},
        Fit{"the interface of another namespace, of the class that is called so too",
            {{"a.ts",
              "export namespace A {\n  export class Foo {\n    run() { return 1; }\n  }\n}\n"
              "export namespace B {\n  export interface Foo { run(): number }\n"
              "  export function go(f: Foo) { return f.run(); }\n}\n"}},
            "A.Foo.run",
            {"a.ts:7"}},
        // Counter-examples.
        Fit{"none, where the class lacks a member",
            {{"a.ts", "export interface Runs { run(): number; stop(): void }\n"
                      "export function go(r: Runs) { return r.run(); }\n"},
             {"b.ts", "export class Job {\n  run() { return 1; }\n}\n"}},
            "Job.run",
            {}},
        Fit{"none, where nothing of a table of options has to be there",
            {{"a.ts", "export interface Look { name?: string; width?: number }\n"
                      "export function go(l: Look) { return l.name; }\n"},
             {"b.ts", "export class Job {\n  name = 'job';\n}\n"}},
            "Job.name",
            {}},
        Fit{"none, where the other is a class as well",
            {{"a.ts", "export class Runs { run() { return 1; } }\n"
                      "export function go(r: Runs) { return r.run(); }\n"},
             {"b.ts", "export class Job {\n  run() { return 1; }\n}\n"}},
            "Job.run",
            {}},
        Fit{"none, where the class says that it is one, and goes along",
            {{"a.ts", kRuns},
             {"b.ts", "import { Runs } from './a';\n"
                      "export class Job implements Runs {\n  run() { return 1; }\n}\n"}},
            "Job.run",
            {}}));

} // namespace
} // namespace ulsp::test
