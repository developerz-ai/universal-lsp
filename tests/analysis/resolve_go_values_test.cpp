// What a Go value is by how it is come by (types/go_types.hpp): out of a channel or a map, one of a
// list of structs without a name, made by an alias, in a case of a type switch. And which variable
// a name is: `:=` makes none where its block has one, and no value gives a variable another type.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class GoValues : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(GoValues, HaveTheTypeThatTheLanguageSays) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// Of `code`, whose function `run` is asked: what it calls or reads of `to`.
EdgeCase go(const char* what, const std::string& code, const std::string& to,
            const std::string& expected = "certain") {
    return {
        what,
        {{"go.mod", "module ex\n\ngo 1.22\n"},
         {"api/api.go", "package api\n\n"
                        "type Object interface{ Show() }\n\n"
                        "type Pod struct{}\n\nfunc (p *Pod) Show() {}\n\n"
                        "type Event struct{ Pod Pod }\n\nfunc (e Event) Show() {}\n\n"
                        "type List struct {\n\tByName map[string]*Pod\n\tCases []struct{ Of Pod "
                        "}\n}\n\n"
                        "type Watcher interface{ ResultChan() <-chan Event }\n\n"
                        "func NewPod() (*Pod, error) { return nil, nil }\n\n"
                        "func Both() (error, Object) { return nil, nil }\n"},
         {"a.go", "package a\n\nimport \"ex/api\"\n\n" + code}},
        "a.go:run",
        to,
        expected};
}

const std::string kPod = "api/api.go:Pod.Show";
const std::string kEvent = "api/api.go:Event.Show";
const std::string kObject = "api/api.go:Object.Show";

INSTANTIATE_TEST_SUITE_P(
    Channels, GoValues,
    ::testing::Values(
        go("one that it gives",
           "func run(ch chan api.Event) {\n\tevent := <-ch\n\tevent.Show()\n}\n", kEvent),
        go("one, and whether there was one",
           "func run(ch <-chan *api.Event) {\n\tevent, ok := <-ch\n\t_ = ok\n\tevent.Show()\n}\n",
           kEvent),
        go("no name for it", "func run(ch chan api.Event) { (<-ch).Show() }\n", kEvent),
        go("all of it",
           "func run(ch chan api.Event) {\n\tfor event := range ch {\n\t\tevent.Show()\n\t}\n}\n",
           kEvent),
        go("that a method of another file gives",
           "func run(w api.Watcher) {\n\tfor event := range w.ResultChan() {\n"
           "\t\tevent.Show()\n\t}\n}\n",
           kEvent),
        go("one of that",
           "func run(w api.Watcher) {\n\tevent := <-w.ResultChan()\n\tevent.Pod.Show()\n}\n", kPod),
        go("made here", "func run() {\n\tch := make(chan api.Event, 1)\n\t(<-ch).Show()\n}\n",
           kEvent),
        go("a select, whose name is its case's",
           "func run(event api.Pod, ch chan api.Event) {\n\tselect {\n\tcase event := <-ch:\n"
           "\t\tevent.Show()\n\t}\n}\n",
           kEvent),
        go("a select that writes to the name there is",
           "func run(event api.Object, ch chan api.Event) {\n\tselect {\n\tcase event = <-ch:\n"
           "\t\tevent.Show()\n\t}\n}\n",
           kObject)));

INSTANTIATE_TEST_SUITE_P(
    Maps, GoValues,
    ::testing::Values(
        go("one by its key",
           "func run(pods map[string]*api.Pod) {\n\tpod, ok := pods[\"a\"]\n\t_ = ok\n"
           "\tpod.Show()\n}\n",
           kPod),
        go("each of them",
           "func run(pods map[string]api.Pod) {\n\tfor _, pod := range pods {\n\t\tpod.Show()\n"
           "\t}\n}\n",
           kPod),
        go("a field's of another file",
           "func run(l api.List) {\n\tfor _, pod := range l.ByName {\n\t\tpod.Show()\n\t}\n}\n",
           kPod),
        go("made here",
           "func run() {\n\tpods := make(map[string]api.Pod)\n\tpods[\"a\"].Show()\n}\n", kPod),
        go("written out",
           "func run() {\n\tpods := map[string]api.Pod{\"a\": {}}\n\tpods[\"a\"].Show()\n}\n",
           kPod),
        go("the key is none",
           "func run(pods map[string]api.Pod) {\n\tfor pod := range pods {\n\t\tpod.Show()\n"
           "\t}\n}\n",
           kPod, "candidate")));

INSTANTIATE_TEST_SUITE_P(
    TypesWithoutAName, GoValues,
    ::testing::Values(
        go("a list of structs",
           "func run() {\n\ttests := []struct {\n\t\tname string\n\t\tpod  *api.Pod\n\t}{{name: "
           "\"a\"}}\n"
           "\tfor _, tc := range tests {\n\t\ttc.pod.Show()\n\t}\n}\n",
           kPod),
        go("the field that is read, and no other of its name",
           "type other struct{ name string }\n\n"
           "func run() {\n\ttests := []struct{ name string }{}\n"
           "\tfor _, tc := range tests {\n\t\tprintln(tc.name)\n\t}\n}\n",
           "a.go:run.name"),
        go("a function that a field holds",
           "type other struct{ check func() }\n\n"
           "func run() {\n\ttests := map[string]struct{ check func() }{}\n"
           "\tfor _, tc := range tests {\n\t\ttc.check()\n\t}\n}\n",
           "a.go:run.check"),
        go("in a field of another file",
           "func run(l api.List) {\n\tfor _, tc := range l.Cases {\n\t\ttc.Of.Show()\n\t}\n}\n",
           kPod),
        go("what it has by embedding is not read",
           "func run() {\n\tfor _, tc := range []struct{ api.Pod }{{}} {\n\t\ttc.Show()\n\t}\n}\n",
           kPod, "candidate"),
        go("a list that is written out",
           "func run() {\n\tpods := []api.Pod{{}}\n\tpods[0].Show()\n}\n", kPod),
        go("an array", "func run() {\n\tpods := [...]*api.Pod{{}}\n\tpods[0].Show()\n}\n", kPod),
        go("a parameter's array", "func run(pods [2]api.Pod) { pods[0].Show() }\n", kPod)));

INSTANTIATE_TEST_SUITE_P(
    OtherNames, GoValues,
    ::testing::Values(
        go("a literal of an alias",
           "type Case = api.Pod\n\nfunc run() {\n\tc := Case{}\n\tc.Show()\n}\n", kPod),
        go("a literal of an alias of the function",
           "func run() {\n\ttype Case = api.Pod\n\tc := &Case{}\n\tc.Show()\n}\n", kPod),
        go("a value made an alias",
           "type Case = api.Event\n\nfunc run(e other) {\n\tc := Case(e)\n\tc.Show()\n}\n\n"
           "type other struct{ Pod api.Pod }\n",
           kEvent),
        go("the second field of a type",
           "type pair struct{ a, b *api.Pod }\n\nfunc run(p pair) { p.b.Show() }\n", kPod),
        go("a case of a type switch",
           "func run(x api.Object) {\n\tswitch x := x.(type) {\n\tcase api.Event:\n"
           "\t\tprintln(x)\n\tcase *api.Pod:\n\t\tx.Show()\n\t}\n}\n",
           kPod),
        go("a case of two types",
           "func run(x any) {\n\tswitch x := x.(type) {\n\tcase api.Event, *api.Pod:\n"
           "\t\tx.Show()\n\t}\n}\n",
           kPod, "candidate")));

// `s, err := api.NewPod()` gives the `s` of its block a value, and that stays an `api.Object`.
INSTANTIATE_TEST_SUITE_P(
    WhichVariable, GoValues,
    ::testing::Values(
        go("a parameter",
           "func run(s api.Object) {\n\ts, err := api.NewPod()\n\t_ = err\n\ts.Show()\n}\n",
           kObject),
        go("one of the block",
           "func run() {\n\tvar s api.Object\n\ts, err := api.NewPod()\n\t_ = err\n\ts.Show()\n}\n",
           kObject),
        go("one whose type is not told",
           "func run() {\n\t_, s := api.Both()\n\ts, err := api.NewPod()\n\t_ = err\n"
           "\ts.Show()\n}\n",
           kPod, "candidate"),
        go("a new one in a block below",
           "func run(s api.Object) {\n\tif true {\n\t\ts, err := api.NewPod()\n\t\t_ = err\n"
           "\t\ts.Show()\n\t}\n}\n",
           kPod),
        go("a new one in a function of its own",
           "func run(s api.Object) {\n\tfunc() {\n\t\ts, err := api.NewPod()\n\t\t_ = err\n"
           "\t\ts.Show()\n\t}()\n}\n",
           kPod),
        go("a loop that writes to one there is",
           "func run(pods []*api.Pod) {\n\tvar o api.Object\n\tfor _, o = range pods {\n"
           "\t\to.Show()\n\t}\n}\n",
           kObject),
        go("that of a case of two types",
           "func run(x any) {\n\tswitch x := x.(type) {\n\tcase api.Object, api.Event:\n"
           "\t\tx, err := api.NewPod()\n\t\t_ = err\n\t\tx.Show()\n\t}\n}\n",
           kPod, "candidate"),
        go("what the function gives by its name",
           "var pod = api.Event{}\n\nfunc run() (pod *api.Pod, err error) {\n\tpod.Show()\n"
           "\treturn\n}\n",
           kPod),
        go("that of a function of its own",
           "func run(pod api.Event) {\n\t_ = func() (pod, other *api.Pod) {\n\t\tpod.Show()\n"
           "\t\treturn\n\t}\n}\n",
           kPod)));

TEST(GoReceivers, AreTheVariableThatTheBodyGivesAValue) {
    auto c = go("a receiver",
                "type Mine struct{}\n\nfunc (m *Mine) Show() {}\n\n"
                "func more() (*Mine, error) { return nil, nil }\n\n"
                "func (m *Mine) run() {\n\tm, err := more()\n\t_ = err\n\tm.Show()\n}\n",
                "a.go:Mine.Show");
    c.from = "a.go:Mine.run";
    EXPECT_EQ(test::edge(c), c.expected);
}

} // namespace
