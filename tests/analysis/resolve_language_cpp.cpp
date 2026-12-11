TEST(Resolve, CppUsingNamespaceTypeLookupsStayConservative) {
    CodeGraph g;
    test::load(g, {{"store.hpp", "namespace lib::detail { class Store {}; }\n"},
                   {"wrapper.hpp", "#include \"store.hpp\"\n"},
                   {"unrelated.hpp", "namespace app { class Store {}; }\n"},
                   {"competing_wrapper.hpp", "#include \"unrelated.hpp\"\n"},
                   {"actual.cpp", "#include \"wrapper.hpp\"\n"
                                  "namespace { using namespace lib::detail;\n"
                                  "void actual(const Store&) {} }\n"},
                   {"unseen.cpp", "using namespace lib::detail;\n"
                                  "void unseen(const Store&) {}\n"},
                   {"late.cpp", "#include \"wrapper.hpp\"\n"
                                "namespace { void late(const Store&) {}\n"
                                "using namespace lib::detail; }\n"},
                   {"sibling.cpp", "#include \"wrapper.hpp\"\n"
                                   "namespace sibling { using namespace lib::detail; }\n"
                                   "void outside(const Store&) {}\n"},
                   {"competing.cpp", "#include \"wrapper.hpp\"\n"
                                     "#include \"competing_wrapper.hpp\"\n"
                                     "using namespace lib::detail; using namespace app;\n"
                                     "void competing(const Store&) {}\n"}});
    for (const std::string_view from : {"actual.cpp:actual", "unseen.cpp:unseen", "late.cpp:late",
                                        "sibling.cpp:outside", "competing.cpp:competing"}) {
        SCOPED_TRACE(from);
        EXPECT_TRUE(has_edge(
            g, std::string(from) +
                   " -references_candidate[heuristic of 2]-> store.hpp:lib::detail::Store"));
        EXPECT_TRUE(
            has_edge(g, std::string(from) +
                            " -references_candidate[heuristic of 2]-> unrelated.hpp:app::Store"));
    }
}

TEST(Resolve, CppSameFileUsingDirectiveResolvesAVisibleSignatureType) {
    CodeGraph g;
    test::load(g, {{"main.cpp", "namespace lib { class Store {}; }\n"
                                "namespace { using namespace lib;\n"
                                "void run(const Store&) {} }\n"},
                   {"independent.cpp", "namespace other { class Store {}; }\n"}});
    const std::string edge = "main.cpp:run -references[resolved]-> main.cpp:lib::Store";
    ASSERT_TRUE(has_edge(g, edge)) << testing::PrintToString(g.dump_edges());

    test::feed(g, "main.cpp",
               "namespace lib { class Store {}; }\n"
               "namespace { void run(const Store&) {}\n"
               "using namespace lib; }\n");
    g.settle();
    EXPECT_FALSE(has_edge(g, edge));
    EXPECT_TRUE(has_edge(g, "main.cpp:run -references_candidate[heuristic of 2]-> "
                            "main.cpp:lib::Store"));
}

TEST(Resolve, CppSameFileUsingDirectiveRejectsIncompleteVisibility) {
    CodeGraph g;
    test::load(g, {{"late.cpp", "namespace lib { class Store {}; }\n"
                                "namespace { void run(const Store&) {}\n"
                                "using namespace lib; }\n"},
                   {"outside.cpp", "namespace lib { class Store {}; }\n"
                                   "namespace { using namespace lib; }\n"
                                   "void run(const Store&) {}\n"},
                   {"conditional.cpp", "namespace lib { class Store {}; }\n"
                                       "namespace {\n#if ENABLE\nusing namespace lib;\n"
                                       "#endif\nvoid run(const Store&) {} }\n"},
                   {"competing.cpp", "namespace lib { class Store {}; }\n"
                                     "namespace other { class Store {}; }\n"
                                     "namespace { using namespace lib; using namespace other;\n"
                                     "void run(const Store&) {} }\n"},
                   {"later_type.cpp", "namespace lib {}\n"
                                      "namespace { using namespace lib;\n"
                                      "void run(const Store&) {} }\n"
                                      "namespace lib { class Store {}; }\n"},
                   {"alias.cpp", "namespace lib { class Store {}; }\n"
                                 "namespace { using namespace lib;\n"
                                 "using Store = int;\nvoid run(const Store&) {} }\n"}});
    for (const std::string_view file : {"late.cpp", "outside.cpp", "conditional.cpp",
                                        "competing.cpp", "later_type.cpp", "alias.cpp"}) {
        SCOPED_TRACE(file);
        EXPECT_FALSE(has_edge(g, std::string(file) + ":run -references[resolved]-> " +
                                     std::string(file) + ":lib::Store"));
    }
}

// Fixture test cases for 8 C++ using lookup cases

TEST(Resolve, CppUsingNamespaceIndirectInclude) {
    // Case 1: header using statements through >1 include level
    CodeGraph g;
    test::load(g, {{"use.hpp", "namespace a { int f(); }\nusing namespace a;\n"},
                   {"wrap.hpp", "#include \"use.hpp\"\n"},
                   {"main.cpp", "#include \"wrap.hpp\"\n"
                                "namespace { void test() { a::f(); } }\n"}});
    // The using directive from use.hpp should propagate through wrap.hpp
    // to main.cpp, so a::f is visible
    EXPECT_TRUE(
        has_edge(g, "main.cpp:test -references_candidate[heuristic of 2]-> use.hpp:lib::a::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppUsingNamespaceTransitiveDirectivesNotIncludeAware) {
    // Case 2: transitive directives not include-aware
    CodeGraph g;
    test::load(g, {{"test_a.hpp", "namespace a { int f(); }\n"},
                   {"test_b.hpp", "namespace b { int g(); }\n"},
                   {"main.cpp", "#include \"test_a.hpp\"\n"
                                "using namespace b;\n"
                                "void test() { b::g(); }\n"}});
    // using namespace b should NOT bring in b::g because test_b.hpp is not included
    // The directive from test_b.hpp should not contribute targets
    // Only a::f should be visible (from test_a.hpp which IS included)
    EXPECT_TRUE(
        has_edge(g, "main.cpp:test -references_candidate[heuristic of 2]-> test_a.hpp:lib::a::f"))
        << test::reference_edges(g);
    // b::g should NOT be reachable because test_b.hpp is not included
    // (it would only be a candidate if it were in an included header)
    // The test checks that we don't get a false certain edge
    EXPECT_FALSE(has_edge(g, "main.cpp:test -references[resolved]-> test_b.hpp:lib::b::g"));
}

TEST(Resolve, CppUsingNamespaceAliases) {
    // Case 3: namespace aliases
    CodeGraph g;
    test::load(g, {{"filesystem.hpp", "namespace fs { int f(); }\n"},
                   {"main.cpp", "namespace fs = std::filesystem;\nusing namespace fs;\n"
                                "void test() { fs::f(); }\n"}});
    // fs::f() should resolve through the namespace alias
    // The alias fs = std::filesystem should allow finding fs::f
    EXPECT_TRUE(
        has_edge(g, "main.cpp:test -references_candidate[heuristic]-> filesystem.hpp:fs::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppUsingNamespaceInlineNamespaces) {
    // Case 4: inline namespaces
    CodeGraph g;
    test::load(g, {{"inline_ns.hpp", "namespace a { inline namespace v1 { int f(); } }\n"},
                   {"main.cpp", "#include \"inline_ns.hpp\"\n"
                                "void test() { a::f(); }\n"}});
    // a::f() should find a::v1::f as a::f through inline namespace resolution
    EXPECT_TRUE(
        has_edge(g, "main.cpp:test -references_candidate[heuristic]-> inline_ns.hpp:a::v1::f"))
        << test::reference_edges(g);
    // Also check that a::f is found (the inline namespace is merged into a)
    EXPECT_TRUE(has_edge(g, "main.cpp:test -references_candidate[heuristic]-> inline_ns.hpp:a::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppAdLArgumentDependentLookup) {
    // Case 5: argument-dependent lookup
    // Tests f(x) where x is ns::T and ns::f exists: no ADL, name-only guess stays as candidate
    CodeGraph g;
    test::load(g, {{"arg_directive.hpp", "namespace arg { struct T {}; int f(const T&); }\n"},
                   {"main.cpp", "#include \"arg_directive.hpp\"\n"
                                "void test() { arg::T t; f(t); }\n"}});
    // f(t) should be a name-only guess (candidate), not full ADL resolution
    // The resolver should not perform ADL, just treat as name-only candidate
    // There should be a candidate edge to arg::f
    EXPECT_TRUE(has_edge(
        g, "main.cpp:test -references_candidate[heuristic of 1]-> arg_directive.hpp:arg::f"))
        << test::reference_edges(g);
    // No ADL edge to other namespaces
    EXPECT_FALSE(has_edge(g, "main.cpp:test -references_candidate[heuristic]-> other_ns::f"));
}

TEST(Resolve, CppUsingDeclarationsOfMembers) {
    // Case 6: using-declarations of members (using Base::f;) and using-enum (using enum E;)
    CodeGraph g;
    test::load(g,
               {{"base.hpp", "namespace base { struct E : std::enum { Val1, Val2 }; struct Base { "
                             "int f(); int val; }; }\n"},
                {"derived.hpp", "using Base::f; using enum base::E;\nstruct Derived : Base {};\n"},
                {"main.cpp", "#include \"derived.hpp\"\n"
                             "void test() { Derived d; d.f(); }\n"}});
    // using Base::f should be visible in Derived scope
    EXPECT_TRUE(has_edge(g, "main.cpp:test -references_candidate[heuristic]-> base.hpp:Base::f"))
        << test::reference_edges(g);
    // using enum should bring enum values into scope
    EXPECT_TRUE(
        has_edge(g, "main.cpp:test -references_candidate[heuristic]-> base.hpp:base::E::Val1"))
        << test::reference_edges(g);
    EXPECT_TRUE(
        has_edge(g, "main.cpp:test -references_candidate[heuristic]-> base.hpp:base::E::Val2"))
        << test::reference_edges(g);
}

TEST(Resolve, CppUsingNamespaceLambdasAndNestedClasses) {
    // Case 7: block-scope reach inside lambdas and nested classes
    CodeGraph g;
    test::load(g, {{"outer_ns.hpp", "namespace outer { int f(); }\n"},
                   {"main.cpp", "void test() {\n  using namespace outer;\n"
                                "  auto lambda1 = []() { return f(); };\n"
                                "  struct NestedInsideLambda { void method() { return f(); } };\n"
                                "}\n"}});
    // The using namespace in the enclosing function should apply to lambda body
    // Lambda body should be able to see outer::f
    // Nested class inside lambda should also have access
    EXPECT_TRUE(
        has_edge(g, "main.cpp:lambda1 -references_candidate[heuristic]-> outer_ns.hpp:outer::f"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "main.cpp:NestedInsideLambda::method "
                            "-references_candidate[heuristic]-> outer_ns.hpp:outer::f"))
        << test::reference_edges(g);
}

TEST(Resolve, CppUsingNamespaceIllformedClassBody) {
