// `type Both = Named & { at: Date }`, `type Fake = Partial<Deps>`: an alias has the members of
// what it is made of, in its own file and in any other. One worked out in another way has none
// that are told, and a type that only stands in it lends it nothing: its member stays a guess.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class AliasMembers : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(AliasMembers, AreThoseOfWhatItIsMadeOf) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kNamed = "export interface Named { name(): string; size: number; near: Named }\n"
                           "export interface Timed { at(): Date }\n"
                           "export interface Box<T> { open(): T }\n";

/// The alias `Both` in a file of its own, used in another one as `b`.
EdgeCase across(const char* what, const std::string& alias, const std::string& use = "b.name()",
                const std::string& to = "named.ts:Named.name",
                const std::string& expected = "certain") {
    return {
        what,
        {{"named.ts", kNamed},
         {"both.ts", "import type { Box, Named, Timed } from './named';\nexport " + alias + "\n"},
         {"use.ts", "import type { Both } from './both';\n"
                    "export function run(b: Both) { return " +
                        use + "; }\n"}},
        "use.ts:run",
        to,
        expected};
}

/// The same with the alias where it is used.
EdgeCase here(const char* what, const std::string& alias, const std::string& use = "b.name()",
              const std::string& to = "named.ts:Named.name",
              const std::string& expected = "certain") {
    return {what,
            {{"named.ts", kNamed},
             {"use.ts", "import type { Box, Named, Timed } from './named';\n" + alias +
                            "\nexport function run(b: Both) { return " + use + "; }\n"}},
            "use.ts:run",
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    AnotherFile, AliasMembers,
    ::testing::Values(
        across("another name", "type Both = Named;"), across("both", "type Both = Named & Timed;"),
        across("the second", "type Both = Timed & Named;"),
        across("three", "type Both = Timed & Box<Named> & Named;"),
        across("its own", "type Both = Named & { load(): void };", "b.load()", "both.ts:Both.load"),
        across("beside its own", "type Both = { load(): void } & Named;"),
        across("some of it", "type Both = Partial<Named>;"),
        across("less one", "type Both = Omit<Named, 'size'> & Timed;"),
        across("an interface that extends some", "interface Both extends Omit<Named, 'size'> {}"),
        across("an interface that extends one", "interface Both extends Named {}"),
        across("not of a list of it", "type Both = Named[];", "b.name()", "named.ts:Named.name",
               "candidate"),
        across("not of a record of it", "type Both = Record<string, Named>;", "b.name()",
               "named.ts:Named.name", "candidate"),
        across("not of a type about it", "type Both = Box<Named>;", "b.name()",
               "named.ts:Named.name", "candidate")));

INSTANTIATE_TEST_SUITE_P(
    ThisFile, AliasMembers,
    ::testing::Values(here("another name", "type Both = Named;"),
                      here("both", "type Both = Named & Timed;"),
                      here("three", "type Both = Timed & Box<Named> & Named;"),
                      here("its own", "type Both = Named & { load(): void };", "b.load()",
                           "use.ts:Both.load"),
                      here("beside its own", "type Both = { load(): void } & Named;"),
                      here("an interface", "interface Both extends Named { load(): void }"),
                      here("a member of its base's",
                           "interface Both extends Named { load(): void }", "b.near.name()"),
                      here("a member of one it is made of", "type Both = Named & { load(): void };",
                           "b.near.name()"),
                      here("read only", "type Both = Named;\ntype All = readonly Both[];",
                           "(b as any as All)[0].name()"),
                      here("not of a type about it", "type Both = Box<Named>;", "b.name()",
                           "named.ts:Named.name", "candidate")));

} // namespace
