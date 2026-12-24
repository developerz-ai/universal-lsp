// Which interfaces a Go type implements (resolve/go_interfaces.cpp): nothing names them, so
// every method has to be there, with the same types.
#include "override_edges.hpp"

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::edges_of;
using test::overrides;

const std::string kPort =
    "package port\n\nimport \"io\"\n\ntype Item struct{}\n\ntype Port interface {\n"
    "\tStep(n int, i Item) error\n\tTo(w io.Writer)\n}\n";

std::string go_fake(const std::string& methods) {
    return "package fake\n\nimport (\n\t\"io\"\n\tstore \"example.com/m/port\"\n)\n\n"
           "type Item struct{}\ntype Fake struct{}\n\nvar _ io.Writer\nvar _ store.Item\n\n" +
           methods;
}

std::string go(const std::string& methods) {
    return overrides(edges_of({{"go.mod", "module example.com/m\n"},
                               {"port/port.go", kPort},
                               {"fake/fake.go", go_fake(methods)}}));
}

TEST(Overrides, GoNeedsEveryMethodWithTheSameTypes) {
    const std::string to = "func (f *Fake) To(out io.Writer) {}\n";
    EXPECT_EQ(go("func (f *Fake) Step(a int, b store.Item) error { return nil }\n" + to),
              "Fake.Step>Port.Step Fake.To>Port.To");
    EXPECT_EQ(go("func (f *Fake) Step(a int, b store.Item) error { return nil }\n"), "");
    EXPECT_EQ(go("func (f *Fake) Step(a int) error { return nil }\n" + to), "");
    EXPECT_EQ(go("func (f *Fake) Step(a int, b store.Item) {}\n" + to), "");
    EXPECT_EQ(go("func (f *Fake) Step(a string, b store.Item) error { return nil }\n" + to), "");
    // Its own Item, which an alias may make the other one.
    EXPECT_EQ(go("func (f *Fake) Step(a int, b Item) error { return nil }\n" + to),
              "Fake.Step>Port.Step? Fake.To>Port.To?");
}

TEST(Overrides, GoReadsWhatIsEmbedded) {
    const std::string ports = "package p\n\ntype A interface {\n\tF()\n}\n\ntype B interface {\n"
                              "\tA\n\tG()\n}\n\n";
    test::expect_overrides({
        {"in the interface",
         {{"go.mod", "module m\n"},
          {"a.go", ports + "type T struct{}\n\nfunc (t T) F() {}\nfunc (t T) G() {}\n"}},
         "T.F>A.F T.G>B.G"},
        {"one is missing",
         {{"go.mod", "module m\n"}, {"a.go", ports + "type T struct{}\n\nfunc (t T) G() {}\n"}},
         ""},
        {"in the type",
         {{"go.mod", "module m\n"},
          {"a.go",
           ports + "type Base struct{}\n\nfunc (b Base) F() {}\n\ntype T struct {\n\tBase\n}\n\n"
                   "func (t T) G() {}\n"}},
         "Base.F>A.F T.G>B.G"},
        {"what a library asks for is not known",
         {{"go.mod", "module m\n"},
          {"a.go", "package p\n\nimport \"fmt\"\n\ntype A interface {\n\tfmt.Stringer\n\tF()\n}\n\n"
                   "type T struct{}\n\nfunc (t T) F() {}\n"}},
         "T.F>A.F?"},
        {"each package has its own small ones",
         {{"go.mod", "module m\n"},
          {"p/a.go", "package p\n\ntype A interface {\n\tf()\n}\n"},
          {"q/b.go", "package q\n\ntype T struct{}\n\nfunc (t T) f() {}\n"}},
         ""},
    });
}

// A type that each platform has its own of: what all of them have is proven, and what one has
// is a guess, whichever file came first.
TEST(Overrides, GoAsksATypeInEveryFileThatHasIt) {
    const std::string port = "package p\n\ntype A interface {\n\tF()\n\tG()\n}\n";
    const auto fd = [](const std::string& more) {
        return "package p\n\ntype T struct{" + more + "}\n\nfunc (t T) F() {}\n";
    };
    const std::string g = "\nfunc (t T) G() {}\n";
    const std::string outside = "package p\n\nimport \"gone.org/x\"\n\ntype T struct{ x.Base }\n\n"
                                "func (t T) F() {}\n";
    for (const auto& [one, other, wanted] : std::vector<std::array<std::string, 3>>{
             {fd("") + g, fd("") + g, "T.F>A.F T.G>A.G T.F>A.F T.G>A.G"},
             {fd(""), outside, "T.F>A.F? T.F>A.F?"},
             {fd(""), fd(""), ""}}) {
        for (const bool swapped : {false, true}) {
            graph::CodeGraph g2{parse::LanguageRegistry::builtin()};
            test::load(g2, {{"go.mod", "module m\n"}, {"p/a.go", port}});
            for (const auto& path : {swapped ? "p/fd_windows.go" : "p/fd_linux.go",
                                     swapped ? "p/fd_linux.go" : "p/fd_windows.go"}) {
                test::feed(g2, path, std::string(path) == "p/fd_linux.go" ? one : other);
            }
            g2.settle();
            EXPECT_EQ(overrides(test::reference_edges(g2)), wanted) << swapped << one << other;
        }
    }
}

} // namespace
