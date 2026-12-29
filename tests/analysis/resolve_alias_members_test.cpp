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

/// `Both` with a constant of its name, made of a literal that has a `load` as well.
EdgeCase beside(const char* what, const std::string& type, const std::string& parameter) {
    return {what,
            {{"both.ts", "function make(name: string, all: any): any { return all; }\n" + type +
                             "export const Both = make('Both', { load() {}, other() {} });\n"},
             {"use.ts", "import type { Both, Low } from './both';\n"
                        "export function run(b: " +
                            parameter + ") { b.load(); }\n"}},
            "use.ts:run",
            "both.ts:Both.load",
            "certain"};
}

const std::string kBoth = "export interface Both { load(): void }\n"
                          "export interface Low extends Both { low(): void }\n";

INSTANTIATE_TEST_SUITE_P(
    BesideAConstant, AliasMembers,
    ::testing::Values(beside("an interface has its own alone", kBoth, "Both"),
                      beside("and hands on no more", kBoth, "Low"),
                      EdgeCase{"a type that is the constant's has the constant's",
                               {{"both.ts", "export const Both = { load() {} };\n"
                                            "export type Both = typeof Both;\n"},
                                {"use.ts", "import type { Both } from './both';\n"
                                           "export function run(b: Both) { b.load(); }\n"}},
                               "use.ts:run",
                               "both.ts:Both.load",
                               "certain"}));

// Each of them, however deep the grammar nests the first: `((A & B) & C) & D`.
TEST(AliasOfMany, InheritsFromEach) {
    for (const std::string_view language : {"typescript", "tsx"}) {
        std::string type = "A1";
        std::string names = "A1 ";
        for (const std::string part : {"A2", "Box<A3>", "ns.A4", "A5", "Partial<A6>", "A7", "A8"}) {
            type += " & " + part;
            const auto facts = test::extract(language, "type All = " + type + ";\n");
            std::string found;
            for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
                if (facts.refs.context[r] == extract::RefContext::inherit) {
                    found += std::string(facts.str(facts.refs.name[r])) + " ";
                }
            }
            names += part == "Box<A3>"       ? "Box "
                     : part == "ns.A4"       ? "A4 "
                     : part == "Partial<A6>" ? "A6 "
                                             : part + " ";
            EXPECT_EQ(found, names) << language << ": " << type;
        }
    }
}

} // namespace
