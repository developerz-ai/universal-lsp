// `let body = body(it)`: a local is not seen in what it is made from, so the name there is
// the one around it. After its declaration it is the local.
#include "edge_cases.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class OwnInitializer : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(OwnInitializer, MeansTheNameAround) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase kotlin(const char* what, const std::string& body, const std::string& to,
                const char* expected) {
    return {what,
            {{"shop/Page.kt", "package shop\n\nclass Page(val store: Int) {\n"
                              "    private fun body(n: Int): Int = n\n"
                              "    fun run(): Int {\n        " +
                                  body + "\n    }\n}\n"}},
            "shop/Page.kt:Page.run",
            "shop/Page.kt:Page." + to,
            expected};
}

EdgeCase swift(const char* what, const std::string& body, const std::string& to,
               const char* expected) {
    return {what,
            {{"Sources/Shop/Page.swift", "class Page {\n    var store: Int? = 1\n"
                                         "    private func body(_ n: Int) -> Int? { return n }\n"
                                         "    func run() -> Int {\n        " +
                                             body + "\n    }\n}\n"}},
            "Sources/Shop/Page.swift:Page.run",
            "Sources/Shop/Page.swift:Page." + to,
            expected};
}

EdgeCase go(const char* what, const std::string& body, const std::string& to,
            const char* expected) {
    return {what,
            {{"shop/a.go", "package shop\n\nconst limit = 1\n\nfunc size() int { return 1 }\n\n"
                           "func run() int {\n\t" +
                               body + "\n}\n"}},
            "shop/a.go:run",
            "shop/a.go:" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Languages, OwnInitializer,
    ::testing::Values(
        kotlin("Kotlin: a call", "val body = body(1)\n        return body", "body", "certain"),
        kotlin("Kotlin: a property", "val store = store\n        return store", "store", "certain"),
        kotlin("Kotlin: after it, the local", "val body = 1\n        return body(body)", "body",
               "none"),
        swift("Swift: a call", "let body = body(1)\n        return body ?? 0", "body", "certain"),
        swift("Swift: if let", "if let body = body(1) { return body }\n        return 0", "body",
              "certain"),
        swift("Swift: if let of a property",
              "if let store = store { return store }\n        return 0", "store", "certain"),
        swift("Swift: guard let", "guard let store = store else { return 0 }\n        return store",
              "store", "certain"),
        swift("Swift: in the block of an if let, the local",
              "if let body = other() { return body(1) }\n        return 0", "body", "none"),
        swift("Swift: what a case holds",
              "guard case let .one(store) = other() else { return 0 }\n        return store",
              "store", "none"),
        swift("Swift: each clause of an if",
              "if case let .one(n) = a, case let .pair(m, store) = b { return store + n + m }\n"
              "        return 0",
              "store", "none"),
        swift("Swift: a case that binds nothing",
              "if case let .one(n) = a, case .two(store) = b { return n }\n        return 0",
              "store", "certain"),
        go("Go: a constant", "limit := limit\n\treturn limit", "limit", "certain"),
        go("Go: a call", "size := size()\n\treturn size", "size", "certain"),
        go("Go: var", "var limit = limit\n\treturn limit", "limit", "certain"),
        go("Go: after it, the local", "limit := 2\n\treturn limit", "limit", "none")));

} // namespace
