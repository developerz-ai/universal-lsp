// A constructor that has its class's name is what runs it says: `new Name()`, `super(1)`,
// `: base(1)`. The name alone is the class, inside it and in what extends it too.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

struct Uses {
    const char* language;
    std::map<std::string, std::string> files;
    std::string constructor;        // as an edge names it
    std::vector<std::string> of_it; // every use of it, without its end
    std::vector<std::string> others;
};

void PrintTo(const Uses& u, std::ostream* out) {
    *out << u.language;
}

class ConstructorNames : public ::testing::TestWithParam<Uses> {};

TEST_P(ConstructorNames, AreTheClass) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin(), test::kFixtureRoot};
    test::load(g, GetParam().files);
    auto edges = g.dump_edges();
    std::ranges::sort(edges);
    std::vector<std::string> found;
    const auto end = "-> " + GetParam().constructor;
    for (const auto& e : edges) {
        if (e.ends_with(end) && e.find(" -contains[") == std::string::npos &&
            e.find(" -defines[") == std::string::npos) {
            found.push_back(e.substr(0, e.size() - end.size()));
        }
    }
    EXPECT_EQ(found, GetParam().of_it);
    for (const auto& other : GetParam().others) {
        EXPECT_TRUE(std::ranges::binary_search(edges, other)) << other;
    }
}

INSTANTIATE_TEST_SUITE_P(
    Languages, ConstructorNames,
    ::testing::Values(
        Uses{"Java",
             {{"Name.java", "class Name {\n  Name(int a) {}\n  static int top = 1;\n"
                            "  static Name get() { return new Name(1); }\n"
                            "  static Name own() { return Name.get(); }\n"
                            "  static Name first = Name.get();\n}\n"},
              {"Sub.java", "class Sub extends Name {\n  Sub() { super(1); }\n"
                           "  Name make() { return Name.get(); }\n"
                           "  int val() { return Name.top; }\n"
                           "  class In { Name deep() { return Name.get(); } }\n}\n"}},
             "Name.java:Name.Name",
             {"Sub.java:Sub.Sub -calls[resolved]"},
             {"Name.java:Name.own -calls[resolved]-> Name.java:Name.get",
              "Name.java:Name.own -references[resolved]-> Name.java:Name",
              "Name.java:Name.first -references[resolved]-> Name.java:Name",
              "Sub.java:Sub.make -calls[resolved]-> Name.java:Name.get",
              "Sub.java:Sub.val -reads[resolved]-> Name.java:Name.top",
              "Sub.java:Sub.val -references[resolved]-> Name.java:Name"}},
        Uses{
            "C#",
            {{"Name.cs", "class Name {\n  public Name(int a) {}\n"
                         "  public static Name Get() { return new Name(1); }\n"
                         "  static Name Own() { return Name.Get(); }\n"
                         "  string Of() { return nameof(Name); }\n}\n"},
             {"Sub.cs", "class Sub : Name {\n  public Sub() : base(1) {}\n"
                        "  Name Make() { return Name.Get(); }\n}\n"},
             // A class's member never has its name: this `Name()` is of another one.
             {"Use.cs", "class Use { void Run(Box b, object o) { b.Name(); var x = b.Name; } }\n"}},
            "Name.cs:Name.Name",
            {"Sub.cs:Sub.Sub -calls[resolved]"},
            {"Name.cs:Name.Own -calls[resolved]-> Name.cs:Name.Get",
             "Name.cs:Name.Of -references[resolved]-> Name.cs:Name",
             "Sub.cs:Sub.Make -calls[resolved]-> Name.cs:Name.Get",
             "Sub.cs:Sub.Make -references[resolved]-> Name.cs:Name"}},
        // `p.second.file` of a type nobody knows is a guess, and a constructor is none of it.
        Uses{"C++",
             {{"os.hpp",
               "struct file {\n  file(int a) {}\n  static file open() { return file(1); }\n};\n"
               "struct Sub : file {\n  Sub() : file(1) {}\n"
               "  file make() { return file::open(); }\n};\n"},
              {"use.cpp", "struct Place { int file; };\n"
                          "void each(std::vector<All>& all) {\n"
                          "  for (const auto& p : all) { use(p.second.file); }\n}\n"}},
             "os.hpp:file::file",
             {"os.hpp:file::open -calls[resolved]"},
             {"use.cpp:each -reads_candidate[heuristic of 1]-> use.cpp:Place::file"}},
        Uses{"C++, one written outside its class",
             {{"os.cpp", "namespace io {\nstruct file { file(int a); };\n"
                         "file::file(int a) {}\n}\n"},
              {"use.cpp", "struct Place { int file; };\n"
                          "void each(std::vector<All>& all) {\n"
                          "  for (const auto& p : all) { use(p.second.file); }\n}\n"}},
             "os.cpp:io::file::file",
             {},
             {"use.cpp:each -reads_candidate[heuristic of 1]-> use.cpp:Place::file"}},
        // Here the name is the constructor's own: `this.constructor` is that function.
        Uses{"TypeScript",
             {{"name.ts", "export class Name {\n  constructor(a: number) {}\n"
                          "  kind() { return this.constructor; }\n}\n"}},
             "name.ts:Name.constructor",
             {"name.ts:Name.kind -reads[resolved]"},
             {}}));

} // namespace
