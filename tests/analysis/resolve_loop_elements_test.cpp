// `for _, item := range items { item.Label() }`: the name has the type of an element, as
// `items[0]` has (types/conditions.cpp, declares). Certain for an array, by the type it is
// declared or made with; the key of a loop, a pattern and what is no array are not known.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class LoopElements : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(LoopElements, HaveTheirMembers) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase go(const char* what, const std::string& run, const std::string& expected = "certain") {
    return {what,
            {{"go.mod", "module ex\n\ngo 1.22\n"},
             {"a.go", "package a\n\ntype Item struct{}\n\n"
                      "func (i Item) Label() string { return \"\" }\n\ntype Other struct{}\n\n"
                      "func (o Other) Label() string { return \"\" }\n\n"
                      "type Shop struct{ items []*Item }\n\n" +
                          run}},
            "a.go:run",
            "a.go:Item.Label",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Go, LoopElements,
    ::testing::Values(
        go("a parameter's",
           "func run(items []Item) {\n\tfor _, it := range items {\n\t\tit.Label()\n\t}\n}\n"),
        go("a field's of pointers",
           "func run(s *Shop) {\n\tfor _, it := range s.items {\n\t\tit.Label()\n\t}\n}\n"),
        go("the name of what is iterated",
           "func run(it []Item) {\n\tfor _, it := range it {\n\t\tit.Label()\n\t}\n}\n"),
        go("the index",
           "func run(items []Item) {\n\tfor it := range items {\n\t\tit.Label()\n\t}\n}\n",
           "candidate"),
        go("a map's",
           "func run(items map[string]Item) {\n\tfor _, it := range items {\n"
           "\t\tit.Label()\n\t}\n}\n",
           "candidate"),
        go("the parameter's again after the loop",
           "func run(items []Other, it Item) {\n\tfor _, it := range items {\n\t\t_ = it\n"
           "\t}\n\tit.Label()\n}\n")));

EdgeCase ts(const char* what, const std::string& run, const std::string& expected = "certain") {
    return {what,
            {{"a.ts", "class Item { label() {} }\nclass Other { label() {} }\n" + run}},
            "a.ts:run",
            "a.ts:Item.label",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    TypeScript, LoopElements,
    ::testing::Values(
        ts("of a parameter",
           "function run(items: Item[]) { for (const it of items) { it.label(); } }\n"),
        ts("of an array made here",
           "function run() { const items = [new Item()]; for (const it of items) it.label(); }\n"),
        ts("in: the keys",
           "function run(items: Item[]) { for (const it in items) { it.label(); } }\n",
           "candidate"),
        ts("a pattern",
           "function run(items: Item[]) { for (const { it } of items) { it.label(); } }\n",
           "candidate"),
        ts("a set", "function run(items: Set<Item>) { for (const it of items) { it.label(); } }\n",
           "certain"),
        ts("a container of no table",
           "function run(items: Shelf<Item>) { for (const it of items) { it.label(); } }\n",
           "candidate"),
        ts("no list",
           "function run(items: Record<string, Item>) { for (const it of items) { it.label(); } "
           "}\n",
           "candidate"),
        ts("an outer name after the loop",
           "function run(items: Item[], it: any) {\n  for (const it of items) {}\n"
           "  it.label();\n}\n",
           "candidate")));

EdgeCase python(const char* what, const std::string& run, const std::string& expected) {
    return {what,
            {{"a.py", "class Item:\n    def label(self): pass\n\n\n"
                      "class Other:\n    def label(self): pass\n\n\n" +
                          run}},
            "a.py:run",
            "a.py:Item.label",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Others, LoopElements,
    ::testing::Values(
        python("Python: a list",
               "def run(items: list[Item]):\n    for it in items:\n        it.label()\n",
               "certain"),
        python("Python: a pair",
               "def run(items: list[Item]):\n    for i, it in items:\n        it.label()\n",
               "candidate"),
        EdgeCase{"JavaScript: an array of instances",
                 {{"a.js", "class Item { label() {} }\nclass Other { label() {} }\n"
                           "function run() { for (const it of [new Item()]) { it.label(); } }\n"}},
                 "a.js:run",
                 "a.js:Item.label",
                 "certain"},
        EdgeCase{"Swift: an array",
                 {{"a.swift", "class Item { func label() {} }\nclass Other { func label() {} }\n"
                              "func run(items: [Item]) { for it in items { it.label() } }\n"}},
                 "a.swift:run",
                 "a.swift:Item.label",
                 "certain"}));

} // namespace
