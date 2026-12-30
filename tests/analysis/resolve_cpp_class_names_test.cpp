// Class names in C++ that are no use of the class, and members that come from
// a base: template specializations, test heads, `class X : Base<T>`.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;

std::string edges(const std::map<std::string, std::string>& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

std::string edges(const std::string& main) {
    return edges(std::map<std::string, std::string>{{"main.cpp", main}});
}

bool has(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

// `fmt::format(x)` meant the `format` of a specialization of `fmt::formatter`
// when the specialization was no class and its members fell to the namespace.
TEST(CppClassNames, ASpecializationOwnsItsMembers) {
    const std::string lib = "#pragma once\nnamespace lib {\n"
                            "template <typename T> struct writer { int pad; };\n"
                            "int write(int);\n}\n";
    const auto out = edges({{"lib.hpp", lib},
                            {"main.cpp", "#include \"lib.hpp\"\nstruct point {};\n"
                                         "namespace lib {\ntemplate <> struct writer<point> {\n"
                                         "  int write(int n) const { return n; }\n};\n}\n"
                                         "int run() { return lib::write(1); }\n"}});
    EXPECT_TRUE(has(out, "main.cpp:run -calls[resolved]-> lib.hpp:lib::write")) << out;
}

TEST(CppClassNames, ASpecializationIsNamedWithItsArguments) {
    const auto facts =
        test::extract("cpp", "namespace a {\ntemplate <typename T> struct X {};\n"
                             "template <> struct X<int> { void f(); };\n"
                             "template <typename T>\nstruct X<T*,\n   (1 > 0)> { void g(); };\n}\n"
                             "template <> class a::X<a::Y> { void h(); };\n");
    std::vector<std::string> names;
    for (std::size_t d = 0; d < facts.defs.size(); ++d) {
        names.emplace_back(facts.str(facts.defs.qualified_name[d]));
    }
    EXPECT_EQ(names, (std::vector<std::string>{"a", "a::X", "a::X<int>", "a::X<int>::f",
                                               "a::X<T*, (1 > 0)>", "a::X<T*, (1 > 0)>::g",
                                               "a::X<a::Y>", "a::X<a::Y>::h"}));
}

TEST(CppClassNames, TheHeadOfASpecializationIsNoUse) {
    const std::string lib = "namespace a {\ntemplate <typename T> struct X {};\n"
                            "template <> struct X<int> {};\n}\n";
    EXPECT_EQ(edges(lib), "");
    // Elsewhere the name means the template, not one of its specializations.
    EXPECT_EQ(edges(lib + "void f() { a::X<int> x; }\n"),
              "main.cpp:f -references[resolved]-> main.cpp:a::X\n");
}

/// Godot's `PtrToArg<P>::convert(...)` (core/variant/binder_common.h): the template has no body,
/// and which of those written out is meant, `P` decides, not the file.
TEST(CppClassNames, ATemplateWithNoBodyIsNoneOfItsSpecializationsForCertain) {
    const std::map<std::string, std::string> files{
        {"conv.hpp", "#pragma once\ntemplate <typename T> struct Conv;\n"
                     "template <> struct Conv<int> { static int get(int); };\n"},
        {"main.cpp", "#include \"conv.hpp\"\n"
                     "template <> struct Conv<long> { static int get(int); };\n"
                     "template <typename P> int run(int v) { return Conv<P>::get(v); }\n"}};
    const auto out = edges(files);
    for (const std::string to : {"conv.hpp:Conv<int>", "main.cpp:Conv<long>"}) {
        EXPECT_TRUE(has(out, "main.cpp:run -references_candidate[heuristic of 2]-> " + to + "\n"))
            << out;
        EXPECT_TRUE(has(out, "main.cpp:run -calls_candidate[heuristic of 2]-> " + to + "::get"))
            << out;
    }
}

TEST(CppClassNames, AMemberOfASpecializationSeesItsOwn) {
    const auto out = edges("namespace a {\ntemplate <typename T> struct X {};\nint g();\n"
                           "template <> struct X<int> { int g(); int f() { return g(); } };\n}\n");
    EXPECT_TRUE(has(out, "main.cpp:a::X<int>::f -calls[resolved]-> main.cpp:a::X<int>::g")) << out;
}

TEST(CppClassNames, ATestsNameIsNoType) {
    const auto out = edges("struct format_int {};\nstruct Fix {};\n"
                           "TEST(format_int, format_int) { int x = 1; }\n"
                           "TEST_F(Fix, format_int) { int x = 1; }\n");
    EXPECT_FALSE(has(out, "-> main.cpp:format_int")) << out;
    EXPECT_TRUE(has(out, "-references[resolved]-> main.cpp:Fix")) << out;
}

TEST(CppClassNames, ATemplateBaseIsFollowed) {
    const auto out = edges("template <typename T> struct Base { void set(int); };\nvoid set(int);\n"
                           "struct D : Base<int> { void run() { set(1); } };\n");
    EXPECT_TRUE(has(out, "main.cpp:D -extends[resolved]-> main.cpp:Base")) << out;
    EXPECT_TRUE(has(out, "main.cpp:D::run -calls[resolved]-> main.cpp:Base::set")) << out;
}

// The base's class is there by name, not in view: its member may hide the
// function. A base no class here is named after hides nothing known.
TEST(CppClassNames, ABaseThatMayHaveTheNameLeavesAGuess) {
    const std::string base = "#pragma once\nnamespace far { struct Base { void set(int); }; }\n";
    const auto with = [&](const std::string& from) {
        return edges({{"base.hpp", base},
                      {"main.cpp",
                       "void set(int);\nstruct D : " + from + " { void run() { set(1); } };\n"}});
    };
    EXPECT_FALSE(has(with("other::Base"), "main.cpp:D::run -calls[resolved]"))
        << with("other::Base");
    EXPECT_TRUE(has(with("std::thread"), "main.cpp:D::run -calls[resolved]-> main.cpp:set"))
        << with("std::thread");
}

// `class FMT_API buffer { ... }`: with the macro or without it, the class has its
// constructor, methods, fields and base, and they have their uses.
TEST(CppClassNames, AMacroInFrontOfAClassNameChangesNoneOfItsMembers) {
    const auto declared = [](const std::string& api) {
        return edges("#define FMT_API __attribute__((visibility(\"default\")))\n"
                     "struct base { int kept; };\nclass " +
                     api +
                     "buffer : public base {\n public:\n"
                     "  explicit buffer(int n) : size_(n) { grow(); }\n"
                     "  int size() const { return size_; }\n  void grow();\n"
                     " private:\n  int size_;\n};\n"
                     "void buffer::grow() { size_ = size() + kept; }\n"
                     "int run(buffer& b) { b.grow(); return b.size(); }\n");
    };
    const auto with = declared("FMT_API ");
    EXPECT_TRUE(has(with, "-> main.cpp:FMT_API\n")) << with;
    for (const std::string edge : {"buffer -extends[resolved]-> main.cpp:base",
                                   "run -calls[resolved]-> main.cpp:buffer::size",
                                   "run -calls[resolved]-> main.cpp:buffer::grow",
                                   "buffer::buffer -calls[resolved]-> main.cpp:buffer::grow",
                                   "buffer::buffer -writes[resolved]-> main.cpp:buffer::size_",
                                   "buffer::size -reads[resolved]-> main.cpp:buffer::size_",
                                   "buffer::grow -writes[resolved]-> main.cpp:buffer::size_",
                                   "buffer::grow -reads[resolved]-> main.cpp:base::kept"}) {
        EXPECT_TRUE(has(with, "main.cpp:" + edge + "\n")) << edge << "\n" << with;
    }
    std::string rest;
    for (std::size_t at = 0; at < with.size();) {
        const auto line = with.substr(at, with.find('\n', at) + 1 - at);
        rest += line.find("FMT_API") == std::string::npos ? line : "";
        at += line.size();
    }
    EXPECT_EQ(rest, declared(""));
}

// `class Trace { ... } trace;` defines `Trace` beside `trace`. It was `trace::Trace`, and its
// own members, written outside of it, were nobody's.
TEST(CppClassNames, AClassWithAVariableBehindItsBodyKeepsItsName) {
    for (const std::string behind : {"", " trace", " *trace, other[2]", " UNUSED_MARK"}) {
        const auto out = edges(
            {{"a.h",
              "class Trace {\n public:\n  void push(int n);\n  int last;\n}" + behind + ";\n"},
             {"a.cpp", "#include \"a.h\"\nvoid Trace::push(int n) { last = n; }\n"},
             {"main.cpp", "#include \"a.h\"\nint run(Trace& t) { t.push(1); return t.last; }\n"}});
        for (const std::string edge : {"a.cpp:Trace::push -writes[resolved]-> a.h:Trace::last",
                                       "main.cpp:run -calls[resolved]-> a.h:Trace::push",
                                       "main.cpp:run -reads[resolved]-> a.h:Trace::last"}) {
            EXPECT_TRUE(has(out, edge + "\n")) << behind << ": " << edge << "\n" << out;
        }
    }
}

// Behind a constructor's `:` stands a field, a base or the class itself: a type is used there as
// `Shape(1)` uses it.
TEST(CppClassNames, AnInitializerNamesABase) {
    const std::string far = "namespace shop {\nstruct Base { Base(int); };\n"
                            "template <class T> struct Pile { Pile(T); };\n}\n"
                            "struct Shape { Shape(int); };\n"
                            "template <class T> struct Box { Box(T); };\n"
                            "using Alias = Shape;\n";
    const auto run = [&](const std::string& cls) {
        return edges({{"far.hpp", "#pragma once\n" + far},
                      {"main.cpp", "#include \"far.hpp\"\n" + cls + "\n"}});
    };
    const auto uses = [](const std::string& name) {
        return "main.cpp:Run::Run -calls[resolved]-> far.hpp:" + name + "\n";
    };
    const std::vector<std::pair<std::string, std::string>> cases{
        {"struct Run : Shape { Run() : Shape(1) {} };", "Shape"},
        {"struct Run : Shape { Run() : Shape{1} {} };", "Shape"},
        {"struct Run : Shape { Run(); };\nRun::Run() : Shape(1) {}", "Shape"},
        {"struct Run : shop::Base { Run() : shop::Base(1) {} };", "shop::Base"},
        {"struct Run : shop::Base { Run() : Base(1) {} };", "shop::Base"},
        {"struct Run : Box<int> { Run() : Box<int>(1) {} };", "Box"},
        {"struct Run : Box<int> { Run() : Box(1) {} };", "Box"},
        {"struct Run : shop::Pile<int> { Run() : shop::Pile<int>(1) {} };", "shop::Pile"},
        {"template <class T> struct Run : Box<T> { Run() : Box<T>(1) {} };", "Box"},
        {"struct Run : Alias { Run() : Alias(1) {} };", "Alias"},
    };
    for (const auto& [cls, name] : cases) {
        const auto out = run(cls);
        EXPECT_TRUE(has(out, uses(name))) << cls << "\n" << out;
        EXPECT_FALSE(has(out, "Run::Run -writes")) << cls << "\n" << out;
    }
    const auto own = run("struct Run { Run(int); Run() : Run(1) {} };");
    EXPECT_TRUE(has(own, "main.cpp:Run::Run -calls[resolved]-> main.cpp:Run\n")) << own;
}

TEST(CppClassNames, AnInitializerOfAnotherNameSaysNothingOfAType) {
    const auto field = edges("struct Shape { Shape(int); };\n"
                             "struct Run { int Shape; Run() : Shape(1) {} };\n");
    EXPECT_TRUE(has(field, "Run::Run -writes[resolved]-> main.cpp:Run::Shape\n")) << field;
    EXPECT_FALSE(has(field, "-> main.cpp:Shape\n")) << field;
    // The base is a library's, whatever is called so here: a class, or another one's field.
    for (const std::string base : {"lib::Shape", "lib::Shape<int>"}) {
        const auto out = edges("struct Shape { Shape(int); };\nstruct Door { int Shape; };\n"
                               "struct Run : " +
                               base + " { Run() : Shape(1) {} };\n");
        EXPECT_FALSE(has(out, "Run::Run -")) << base << "\n" << out;
    }
    // Known limit: the alias is not held against the base that the head names.
    const auto alias = edges("struct Shape { Shape(int); };\nusing Alias = Shape;\n"
                             "struct Run : Shape { Run() : Alias(1) {} };\n");
    EXPECT_FALSE(has(alias, "Run::Run -")) << alias;
}

} // namespace
