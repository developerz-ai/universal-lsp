// Swift (plugins/swift/plugin.lua `types`): declared types, a constant's or
// variable's from its value, members with and without `self`, static members
// through the type, optionals (`?.`, `!`, `??`, `as?`, `if let`) — and what
// must stay unknown: literals, whose type follows their use, a name that takes
// a tuple apart, `try?`, and closures' results.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

const std::string kStore = "class Store {\n"
                           "  let name: String\n"
                           "  static let shared = Store(name: \"s\")\n"
                           "  init(name: String) { self.name = name }\n"
                           "  func get(_ key: String) -> String { return key }\n"
                           "  func next() -> Store { return self }\n"
                           "  static func open() -> Store { Store(name: \"o\") }\n"
                           "}\n"
                           "class Cache { func get(_ key: String) -> String { key } }\n";

/// The type of `needle` in a method of a struct with a few members.
std::string in_method(const std::string& body, std::string_view needle, std::size_t shift = 0) {
    const std::string source = kStore +
                               "struct Repo {\n"
                               "  private var store: Store\n"
                               "  var cache = Cache()\n"
                               "  var spare: Cache? = nil\n"
                               "  func find(id: String) -> Store? { store }\n"
                               "  func pick(_ id: Int, other k: Int = 1) -> Store { store }\n"
                               "  func f(given: Store, any: Any, all: [Store]) {\n" +
                               body + "\n  }\n}\n";
    return test::type_at(test::infer_text("swift", source), source, needle, shift);
}

TEST(TypesSwift, ALocalHasItsDeclaredOrItsValuesType) {
    EXPECT_EQ(in_method("let x = given", "x ="), "Store");
    EXPECT_EQ(in_method("let x: Store? = nil\nlet y = x", "y ="), "Store?");
    EXPECT_EQ(in_method("let x = Store(name: \"a\")", "x ="), "Store");
    EXPECT_EQ(in_method("var x = given.next().next()", "x ="), "Store");
    EXPECT_EQ(in_method("let x = Store.open()", "x ="), "Store");
    EXPECT_EQ(in_method("let x = Store.shared", "x ="), "Store");
    EXPECT_EQ(in_method("let x = self.pick(1, other: 2)", "x ="), "Store");
    EXPECT_EQ(in_method("let x = all", "x ="), "[Store]");
}

TEST(TypesSwift, OptionalsAreSpelledAndLookedThrough) {
    EXPECT_EQ(in_method("let x = find(id: \"a\")", "x ="), "Store?");
    EXPECT_EQ(in_method("let x = find(id: \"a\")!.next()", "x ="), "Store");
    EXPECT_EQ(in_method("let x = find(id: \"a\")?.next()", "x ="), "Store?");
    EXPECT_EQ(in_method("let x = find(id: \"a\") ?? given", "x ="), "Store");
    EXPECT_EQ(in_method("let x = any as! Cache", "x ="), "Cache");
    EXPECT_EQ(in_method("let x = any as? Cache", "x ="), "Cache?");
    EXPECT_EQ(in_method("let x = try given.next()", "x ="), "Store");
    EXPECT_EQ(in_method("let x = try? given.next()", "x ="), "<none>")
        << "an optional of it, which no row says";
}

TEST(TypesSwift, AMemberIsReadWithAndWithoutSelf) {
    EXPECT_EQ(in_method("let x = store", "x ="), "Store");
    EXPECT_EQ(in_method("let x = self.store", "x ="), "Store");
    EXPECT_EQ(in_method("let x = cache", "x ="), "Cache");
    EXPECT_EQ(in_method("let x = spare", "x ="), "Cache?");
    EXPECT_EQ(in_method("let store = Cache()\nlet x = store", "x ="), "Cache")
        << "a local hides the member";
}

// `[K: V]` is a `Dictionary<K, V>`, whatever else is called that.
TEST(TypesSwift, ADictionaryShorthandIsADictionary) {
    EXPECT_EQ(in_method("let d: [String: Store] = [:]\nlet x = d", "x ="),
              "Dictionary<String, Store>");
    EXPECT_EQ(in_method("let d: [String: [Store]]? = nil\nlet x = d", "x ="),
              "Dictionary<String, [Store]>?");
}

// `all[0] = given` writes an element: `all` keeps its type, nothing is declared.
TEST(TypesSwift, AnElementWriteDeclaresNoName) {
    EXPECT_EQ(in_method("var list = all\nlist[0] = given\nlet x = list", "x ="), "[Store]");
}

TEST(TypesSwift, EveryNameOfADeclarationHasItsOwnValue) {
    EXPECT_EQ(in_method("let a = given, b = Cache()\nlet x = b", "x ="), "Cache");
    EXPECT_EQ(in_method("let a = given, b = Cache()\nlet x = a", "x ="), "Store");
    EXPECT_EQ(in_method("let a: Cache, b = given\nlet x = b", "x ="), "Store");
    EXPECT_EQ(in_method("let a: Cache, b = given\nlet x = a", "x ="), "Cache");
}

TEST(TypesSwift, ANameOfATupleIsUnknownAndALoopsIsAnElement) {
    EXPECT_EQ(in_method("let (store, b) = (given, given)\nlet x = store", "x ="), "<none>");
    EXPECT_EQ(in_method("for store in all { let x = store }", "x ="), "Store") << "one of them";
    EXPECT_EQ(in_method("if true { let store = Cache() }\nlet x = store", "x ="), "Store")
        << "a name ends with its block";
}

TEST(TypesSwift, IfLetAndGuardLetUnwrapWhatTheyAreGiven) {
    EXPECT_EQ(
        in_method("if let store = spare, let cache = find(id: \"a\") { let x = cache }", "x ="),
        "Store")
        << "not the member `cache`";
    EXPECT_EQ(in_method("if let store = spare { let x = store }", "x ="), "Cache");
    EXPECT_EQ(in_method("if let spare { let x = spare }", "x ="), "Cache") << "`if let a`: a's";
    EXPECT_EQ(in_method("if let spare, spare.get(\"k\") == \"\" { let x = spare }", "x ="),
              "Cache");
    EXPECT_EQ(in_method("if let store = spare, store.get(\"k\") == \"\" { }", "store.get"), "Cache")
        << "a later condition sees the name an earlier one bound, not the member";
    EXPECT_EQ(in_method("if let store = spare, let x = store.get(\"k\") { }", "store.get"),
              "Cache");
    EXPECT_EQ(
        in_method("guard let store = spare, store.get(\"k\") == \"\" else { return }", "store.get"),
        "Cache");
    EXPECT_EQ(in_method("if let store = spare { } else { let x = store }", "x ="), "Store")
        << "`else` sees the member, not the name the condition bound";
    EXPECT_EQ(in_method("if let store = spare, true { } else if true { let x = store }", "x ="),
              "Store");
    EXPECT_EQ(in_method("guard let store = spare else { return }\nlet x = store", "x ="), "Cache")
        << "`guard`'s name lives on after it";
    EXPECT_EQ(in_method("guard let s = spare, let cache = find(id: \"a\") else { return }\n"
                        "let x = cache",
                        "x ="),
              "Store");
    EXPECT_EQ(in_method("while let next = find(id: \"a\") { let x = next }", "x ="), "Store");
    EXPECT_EQ(in_method("if let store = spare { }\nlet x = store", "x ="), "Store")
        << "the name ends with the block: the member again";
    EXPECT_EQ(in_method("guard let cache = any as? Store else { let x = cache; return }", "x ="),
              "Cache")
        << "`else` sees the member, not the name it would bind";
}

TEST(TypesSwift, LiteralsAreUnknownTheirTypeFollowsTheirUse) {
    EXPECT_EQ(in_method("let x = 1", "x ="), "<none>");
    EXPECT_EQ(in_method("let x = \"s\"", "x ="), "<none>");
    EXPECT_EQ(in_method("let x: Double = 1", "x:"), "Double");
}

TEST(TypesSwift, AParameterHasItsDeclaredTypeWhateverItsLabel) {
    const std::string text = kStore + "func use(_ a: Store, with b: Cache, c: Store? = nil) {\n"
                                      "  let x = a\n  let y = b\n  let z = c\n}\n";
    const auto in = test::infer_text("swift", text);
    EXPECT_EQ(test::type_at(in, text, "x ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "y ="), "Cache");
    EXPECT_EQ(test::type_at(in, text, "z ="), "Store?");
    EXPECT_EQ(test::type_at(in, text, "use"), "(Store, Cache, Store?) -> unknown");
}

TEST(TypesSwift, AnExtensionAddsMembersToItsType) {
    const std::string text = kStore + "extension Store { func twice() -> Cache { Cache() } }\n"
                                      "func use(s: Store) { let x = s.twice() }\n";
    EXPECT_EQ(test::type_at(test::infer_text("swift", text), text, "x ="), "Cache");
}

TEST(TypesSwift, AClosuresParametersHaveTheirDeclaredTypes) {
    const std::string text = kStore +
                             "let f = { (s: Store) -> Cache in let x = s; return Cache() }\n"
                             "let g = { s in let y = s }\n";
    const auto in = test::infer_text("swift", text);
    EXPECT_EQ(test::type_at(in, text, "x ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "y ="), "<none>");
}

TEST(TypesSwift, AStaticMemberIsTheTypes) {
    const std::string text = kStore + "func use() { let x = Store.open().next() }\n";
    EXPECT_EQ(test::type_at(test::infer_text("swift", text), text, "x ="), "Store");
}

TEST(TypesSwift, TheDefinitionColumnHoldsWhatAMethodReturns) {
    const auto f = test::extract("swift", kStore);
    std::string next;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if (f.str(f.defs.qualified_name[d]) == "Store.next") {
            next = std::string(f.str(f.defs.type[d]));
        }
    }
    EXPECT_EQ(next, "Store");
}

} // namespace
