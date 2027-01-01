// C# (plugins/csharp/plugin.lua `types`): declared types of locals, fields,
// properties, parameters and results, `var`, `new`, members with and without
// `this` — and what must stay unknown: overloads, `dynamic`, `object`, a
// lambda's parameter, a name two patterns declare.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

const std::string kStore = "class Store {\n"
                           "  public string Get(string key) => key;\n"
                           "  public Store Next() { return this; }\n"
                           "  public static Store Open() => new Store();\n"
                           "}\n"
                           "class Cache { public string Get(string key) => key; }\n";

/// The type of `needle` in a method of a class with a few members.
std::string in_method(const std::string& body, std::string_view needle, std::size_t shift = 0) {
    const std::string source = kStore +
                               "class Repo {\n"
                               "  Store _store; Cache _cache = new(), _spare;\n"
                               "  public Store Main { get; set; }\n"
                               "  public Cache Side => _cache;\n"
                               "  public static Repo Create() => new Repo();\n"
                               "  public Store Find(string id) => _store;\n"
                               "  public Store Pick(int id) => _store;\n"
                               "  public Cache Pick(string id) => _cache;\n"
                               "  void F(Store given, Store[] all, object any, dynamic dyn) {\n" +
                               body + "\n  }\n}\n";
    return test::type_at(test::infer_text("csharp", source), source, needle, shift);
}

/// The type column extraction stores for the definition `name`.
std::string stored(std::string_view text, std::string_view name) {
    const auto f = test::extract("csharp", text);
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if (f.str(f.defs.qualified_name[d]) == name) {
            return std::string(f.str(f.defs.type[d]));
        }
    }
    return "<no definition>";
}

TEST(TypesCSharp, StoresArityForEveryDeclaringTypeSegment) {
    const auto facts =
        test::extract("csharp", "namespace Shop { class Outer<T> { class Till<U,V> {} } }");
    ASSERT_EQ(facts.defs.size(), facts.defs.csharp_identity.size());
    for (std::size_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.str(facts.defs.name[d]) == "Till") {
            EXPECT_EQ(facts.str(facts.defs.csharp_identity[d]), "Shop.Outer`1.Till`2");
            return;
        }
    }
    FAIL() << "nested Till not extracted";
}

TEST(TypesCSharp, ALocalHasItsDeclaredOrItsValuesType) {
    EXPECT_EQ(in_method("var x = given;", "x ="), "Store");
    EXPECT_EQ(in_method("Store x = null;", "x ="), "Store");
    EXPECT_EQ(in_method("Store? x = null; var y = x;", "y ="), "Store?");
    EXPECT_EQ(in_method("Store x = null, y = null; var z = y;", "z ="), "Store");
    EXPECT_EQ(in_method("var x = new Store();", "x ="), "Store");
    EXPECT_EQ(in_method("Store x = new(); var y = x;", "y ="), "Store");
    EXPECT_EQ(in_method("var x = all[0];", "x ="), "Store");
    EXPECT_EQ(in_method("var x = (Cache)any;", "x ="), "Cache");
    EXPECT_EQ(in_method("var x = given.Next()?.Next();", "x ="), "Store?") << "C# types `?.` so";
    EXPECT_EQ(in_method("var x = given.Next()!.Next();", "x ="), "Store");
    EXPECT_EQ(in_method("var x = Store.Open();", "x ="), "Store");
}

TEST(TypesCSharp, QualifiedConstructionUsesTheWrittenOwnerAndArity) {
    const std::string text = "namespace Shop { class Till { public string Read() => \"\"; }\n"
                             "class Till<T> { public int Read() => 1; } class Only<T> {} }\n"
                             "class Use { void Run() {\n"
                             "  var plain = new Shop.Till().Read();\n"
                             "  var generic = new global::Shop.Till<int>().Read();\n"
                             "  var missing = new Shop.Only().Read();\n"
                             "} }\n";
    const auto in = test::infer_text("csharp", text);
    EXPECT_EQ(test::type_at(in, text, "plain ="), "string");
    EXPECT_EQ(test::type_at(in, text, "generic ="), "int");
    EXPECT_EQ(test::type_at(in, text, "missing ="), "<none>");
}

TEST(TypesCSharp, AMemberIsReadWithAndWithoutThis) {
    EXPECT_EQ(in_method("var x = _store;", "x ="), "Store");
    EXPECT_EQ(in_method("var x = this._store;", "x ="), "Store");
    EXPECT_EQ(in_method("var x = _spare;", "x ="), "Cache") << "the second of one declaration";
    EXPECT_EQ(in_method("var x = Main;", "x ="), "Store");
    EXPECT_EQ(in_method("var x = Side;", "x ="), "Cache");
    EXPECT_EQ(in_method("var x = this.Find(\"a\");", "x ="), "Store");
    EXPECT_EQ(in_method("var x = Repo.Create().Find(\"a\");", "x ="), "Store");
    EXPECT_EQ(in_method("var _store = new Cache(); var x = _store;", "x ="), "Cache")
        << "a local hides the field";
    EXPECT_EQ(in_method("var x = any is Cache _store ? _store : null;", "x ="), "Cache?")
        << "so does a pattern's name";
}

// A user type may declare `operator ==` with any result: a comparison is a
// bool only where every operand is a built-in.
TEST(TypesCSharp, AComparisonIsABoolOnlyBetweenBuiltIns) {
    EXPECT_EQ(in_method("int a = 1; var x = a < 2;", "x ="), "bool");
    EXPECT_EQ(in_method("string s = \"\"; var x = s == null || s != \"b\";", "x ="), "bool");
    EXPECT_EQ(in_method("var x = given == given;", "x ="), "<none>");
    EXPECT_EQ(in_method("var x = given != null;", "x ="), "<none>");
    const std::string sql = "class A { void F(System.Data.SqlTypes.SqlInt32 a,\n"
                            "    System.Data.SqlTypes.SqlInt32 b) { var x = a == b; } }\n";
    EXPECT_EQ(test::type_at(test::infer_text("csharp", sql), sql, "x ="), "<none>");
}

TEST(TypesCSharp, WhatNothingProvesIsUnknown) {
    EXPECT_EQ(in_method("var x = Pick(\"a\");", "x ="), "<none>") << "overloads";
    EXPECT_EQ(in_method("var x = this.Pick(\"a\");", "x ="), "<none>") << "overloads";
    EXPECT_EQ(in_method("var x = dyn.Next();", "x ="), "<none>");
    EXPECT_EQ(in_method("dynamic x = given; var y = x;", "y ="), "dynamic");
    EXPECT_EQ(in_method("object x = given; var y = x.Next();", "y ="), "<none>");
    EXPECT_EQ(in_method("var (x, y) = Both();", "x,"), "<none>");
    EXPECT_EQ(in_method("System.Action<Cache> a = _store => { var x = _store; };", "x ="), "<none>")
        << "a lambda's parameter hides the field";
    EXPECT_EQ(in_method("var q = from _store in all select _store; foreach (var _cache in all) "
                        "{ var x = _cache; }",
                        "x ="),
              "Store")
        << "what the list holds, not the field";
}

TEST(TypesCSharp, ANameEachSwitchSectionDeclaresIsThatSections) {
    const std::string body = "switch (any) {\n"
                             "  case Store one: var a = one; break;\n"
                             "  case Cache other: var b = other; break;\n"
                             "}\n";
    EXPECT_EQ(in_method(body, "a ="), "Store");
    EXPECT_EQ(in_method(body, "b ="), "Cache");
}

TEST(TypesCSharp, ATypesNameWrittenAsAMemberIsTheMember) {
    const std::string text = kStore + "class A {\n  public Store Cache => null;\n"
                                      "  void F() { var x = Cache; var y = Cache.Next(); }\n}\n";
    const auto in = test::infer_text("csharp", text);
    EXPECT_EQ(test::type_at(in, text, "x ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "y ="), "Store");
}

TEST(TypesCSharp, ARecordsParametersAreItsProperties) {
    const std::string text = kStore + "record Order(Store From, int Count);\n"
                                      "class A { void F(Order o) { var x = o.From; } }\n";
    EXPECT_EQ(test::type_at(test::infer_text("csharp", text), text, "x ="), "Store");
}

TEST(TypesCSharp, WhatIsStoredForOtherFiles) {
    const std::string text =
        kStore + "class Box<T> { public T Value; public Store Made; public T Give() => Value; }\n"
                 "class A {\n  Cache _c;\n  public Store P { get; }\n"
                 "  public Cache F() => _c;\n"
                 "  public async System.Threading.Tasks.Task<Store> G() => null;\n"
                 "  public void H() { }\n}\n";
    EXPECT_EQ(stored(text, "A._c"), "Cache");
    EXPECT_EQ(stored(text, "A.P"), "Store");
    EXPECT_EQ(stored(text, "A.F"), "Cache");
    EXPECT_EQ(stored(text, "Box.Made"), "Store");
    EXPECT_EQ(stored(text, "Box.Value"), "") << "a type parameter is no class";
    EXPECT_EQ(stored(text, "Box.Give"), "");
}

TEST(TypesCSharp, AMethodCalledWithoutThisIsTheClasssOwn) {
    const std::string text = kStore +
                             "using System.Threading.Tasks;\n"
                             "class A {\n  Store _s;\n"
                             "  async Task<Store> Load(string id) => _s;\n"
                             "  static Cache Open() => new Cache();\n"
                             "  Store Pick(int n) => _s;\n  Cache Pick(string s) => null;\n"
                             "  async void F(string id) { var x = await Load(id);\n"
                             "    var y = Open();\n    var z = Pick(1); }\n}\n";
    const auto in = test::infer_text("csharp", text);
    EXPECT_EQ(test::type_at(in, text, "x ="), "Store");
    EXPECT_EQ(test::type_at(in, text, "y ="), "Cache");
    EXPECT_EQ(test::type_at(in, text, "z ="), "<none>") << "overloads share one slot";
}

TEST(TypesCSharp, HoverIsSpelledAsTheLanguageIs) {
    const std::string text = kStore + "class A { Store[] All(int n) => null; }\n";
    const auto in = test::infer_text("csharp", text);
    EXPECT_EQ(test::type_at(in, text, "Get(string"), "(string) => string");
    EXPECT_EQ(test::type_at(in, text, "All(int"), "(int) => Store[]");
}

// The first of int, uint, long, ulong that holds it; with `u` of uint, ulong;
// with `l` of long, ulong.
TEST(TypesCSharp, AnIntegerLiteralIsTheFirstTypeThatHoldsIt) {
    EXPECT_EQ(in_method("var x = 2147483647;", "x ="), "int");
    EXPECT_EQ(in_method("var x = 2147483648;", "x ="), "uint");
    EXPECT_EQ(in_method("var x = 0xFFFFFFFF;", "x ="), "uint");
    EXPECT_EQ(in_method("var x = 4294967296;", "x ="), "long");
    EXPECT_EQ(in_method("var x = 9223372036854775808;", "x ="), "ulong");
    EXPECT_EQ(in_method("var x = 4294967296u;", "x ="), "ulong");
    EXPECT_EQ(in_method("var x = 9223372036854775808L;", "x ="), "ulong");
    EXPECT_EQ(in_method("var x = 1_000;", "x ="), "int");
}

TEST(TypesCSharp, OnlyTheNullForgivingOperatorDropsTheNull) {
    EXPECT_EQ(in_method("int? n = null; var old = n++;", "old ="), "int?");
    EXPECT_EQ(in_method("int? n = null; var old = n--;", "old ="), "int?");
    EXPECT_EQ(in_method("Store? s = null; var t = s!;", "t ="), "Store");
}

// `given?.Next()` is null whatever `given` is: that needs the language's null.
// Rules handed straight to inference, past the plugin loader, are refused
// at the safe call, never read as the first of no nullish types.
TEST(TypesCSharp, ASafeCallWithoutANullishTypeIsRefused) {
    auto rules = *types::builtin_type_rules("csharp");
    rules.nullish.clear();
    const std::string source =
        kStore + "class Repo { void F(Store given) { var x = given?.Next(); } }\n";
    try {
        (void)test::infer_with(rules, "csharp", source);
        FAIL() << "expected ConfigError";
    } catch (const ulsp::core::ConfigError& e) {
        EXPECT_NE(std::string(e.what()).find("types.nullish"), std::string::npos) << e.what();
    }
}

} // namespace
