// `api.Kind(s)` is no call in Go: it makes `s` a Kind, and a Kind may be an interface. The name has
// its edge as a called one has, and what is called on the value is the type's.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class GoConversions : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(GoConversions, MakeOneOfTheType) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// What `run` of `file`, of package `a` or of `api` itself, calls of api/api.go, where a Kind, a
/// Pod and an Object each have a `Show`.
EdgeCase made(const char* what, const std::string& file, const std::string& run,
              const std::string& to, const std::string& expected = "certain") {
    const bool own = file.starts_with("api/");
    return {what,
            {{"go.mod", "module ex\n\ngo 1.22\n"},
             {"api/api.go", "package api\n\ntype Object interface{ Show() }\n\n"
                            "type Kind string\n\nfunc (k Kind) Show() {}\n\n"
                            "type Pod struct{}\n\nfunc (p *Pod) Show() {}\n\n"
                            "func Find(name string) *Pod { return nil }\n"},
             {file, (own ? std::string("package api\n\n")
                         : std::string("package a\n\nimport \"ex/api\"\n\n")) +
                        run}},
            file + ":run",
            "api/api.go:" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfAnotherPackage, GoConversions,
    ::testing::Values(
        made("its method at once", "a.go", "func run(s string) { api.Kind(s).Show() }\n",
             "Kind.Show"),
        made("its method by a name", "a.go",
             "func run(s string) {\n\tk := api.Kind(s)\n\tk.Show()\n}\n", "Kind.Show"),
        made("an interface's at once", "a.go", "func run(p *api.Pod) { api.Object(p).Show() }\n",
             "Object.Show"),
        made("an interface's by a name", "a.go",
             "func run(p *api.Pod) {\n\to := api.Object(p)\n\to.Show()\n}\n", "Object.Show"),
        made("and of no type that is made one", "a.go",
             "func run(p *api.Pod) { api.Object(p).Show() }\n", "Pod.Show", "none"),
        made("the type", "a.go", "func run(s string) { _ = api.Kind(s) }\n", "Kind"),
        made("the interface", "a.go", "func run(p *api.Pod) { _ = api.Object(p) }\n", "Object"),
        made("what a function gives", "a.go", "func run(s string) { api.Find(s).Show() }\n",
             "Pod.Show")));

INSTANTIATE_TEST_SUITE_P(
    OfItsPackage, GoConversions,
    ::testing::Values(
        made("the interface", "api/more.go", "func run(p *Pod) { _ = Object(p) }\n", "Object"),
        made("its method at once", "api/more.go", "func run(p *Pod) { Object(p).Show() }\n",
             "Object.Show"),
        made("its method by a name", "api/more.go",
             "func run(p *Pod) {\n\to := Object(p)\n\to.Show()\n}\n", "Object.Show"),
        made("a parameter that is called so", "api/more.go",
             "func run(Object func(*Pod) int, p *Pod) { _ = Object(p) }\n", "Object", "none"),
        made("a variable that is called so", "api/more.go",
             "func run(p *Pod) {\n\tObject := func(*Pod) int { return 1 }\n\t_ = Object(p)\n}\n",
             "Object", "none"),
        made("a method that is called so", "api/more.go",
             "type maker struct{}\n\nfunc (m maker) Object(p *Pod) {}\n\n"
             "func run(m maker, p *Pod) { m.Object(p) }\n",
             "Object", "none")));

TEST(GoInterface, IsMadeInItsOwnFile) {
    const EdgeCase c{"the interface beside it",
                     {{"go.mod", "module ex\n\ngo 1.22\n"},
                      {"a.go", "package a\n\ntype Object interface{ Show() }\n\n"
                               "func run(p any) { _ = Object(p) }\n"}},
                     "a.go:run",
                     "a.go:Object",
                     "certain"};
    EXPECT_EQ(test::edge(c), c.expected);
}

TEST(GoInterface, OfTwoPlatformsIsEitherOne) {
    const std::string one = "package a\n\ntype Object interface{ Show() }\n";
    const EdgeCase c{"one of the two",
                     {{"go.mod", "module ex\n\ngo 1.22\n"},
                      {"a_linux.go", one},
                      {"a_windows.go", one},
                      {"b.go", "package a\n\nfunc run(p any) { _ = Object(p) }\n"}},
                     "b.go:run",
                     "a_linux.go:Object",
                     "candidate"};
    EXPECT_EQ(test::edge(c), c.expected);
}

} // namespace
