// `ulsp map --mode unreferenced`: a definition is on the list when nothing can be seen to use it.
#include "cli_fixture.hpp"

#include <algorithm>
#include <string>
#include <string_view>

namespace ulsp::test {
namespace {

using cli::Exit;

class CliUnused : public CliFixture {};

// What says that it overrides something is called through that, which no file here declares.
TEST_F(CliUnused, WhatOverridesALibrarysMethodIsNotUnused) {
    spit(repo() / "over/A.java", "class A extends lib.Base {\n  @Override void zapJava() {}\n"
                                 "  void spareJava() {}\n}\n");
    spit(repo() / "over/b.kt", "class B : lib.Base() {\n  override fun zapKotlin() {}\n}\n");
    spit(repo() / "over/c.cs",
         "class C : Lib.Base {\n  protected override void ZapSharp() {}\n}\n");
    spit(repo() / "over/d.swift", "class D: LibBase {\n  override func zapSwift() {}\n}\n");
    spit(repo() / "over/e.scala", "class E extends Lib {\n  override def zapScala(): Int = 1\n}\n");
    spit(repo() / "over/f.ts", "class F extends LibBase {\n  override zapScript() {}\n}\n");
    spit(repo() / "over/g.py", "from typing import override\n\n\nclass G(LibBase):\n"
                               "    @override\n    def zap_python(self): ...\n");
    spit(repo() / "over/h.php", "<?php\nclass H extends LibBase {\n"
                                "  #[\\Override] protected function zapPhp() {}\n}\n");
    spit(repo() / "over/i.dart", "class I extends LibBase {\n  @override\n  // why\n  @protected\n"
                                 "  void zapDart() {}\n  void spareDart() {}\n"
                                 "  @override\n  int get zapGetter => 1;\n}\n");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto r = run({"map", "--mode", "unreferenced", "over"});
    EXPECT_NE(r.out.find("A.spareJava"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("I.spareDart"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("or they override what is not indexed"), std::string::npos) << r.out;
    for (const char* overrides : {"zapJava", "zapKotlin", "ZapSharp", "zapSwift", "zapScala",
                                  "zapScript", "zap_python", "zapPhp", "zapDart", "zapGetter"}) {
        EXPECT_EQ(r.out.find(overrides), std::string::npos) << overrides << "\n" << r.out;
    }
}

TEST_F(CliUnused, CppOperatorsAreIndexedButNotReportedAsUnreferenced) {
    spit(repo() / "ops/till.cpp", R"cpp(
struct Till {
    int operator[](int i) const { return i; }
    explicit operator bool() const { return true; }
};
bool operator==(const Till&, const Till&) { return true; }
void operatorHelper() {}
)cpp");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);

    for (const std::string_view name : {"Till::operator[]", "Till::operator bool", "operator=="}) {
        const auto found = run({"search", name, "--json"});
        ASSERT_EQ(found.exit, Exit::ok) << found.err;
        const auto doc = found.json();
        const auto hits = doc.root().require("data").require("hits").elements();
        const auto kind = name.starts_with("Till::") ? "method" : "function";
        ASSERT_TRUE(std::ranges::any_of(hits,
                                        [&](const auto& hit) {
                                            return hit.require("name").as_string() == name &&
                                                   hit.require("path").as_string() ==
                                                       "ops/till.cpp" &&
                                                   hit.require("kind").as_string() == kind;
                                        }))
            << name << "\n"
            << found.out;
    }

    // This fixture has no calls to the operators, spelled out or implicit.
    const auto r = run({"map", "--mode", "unreferenced", "ops"});
    ASSERT_EQ(r.exit, Exit::ok) << r.err;
    EXPECT_EQ(r.out.find("Till::operator[]"), std::string::npos) << r.out;
    EXPECT_EQ(r.out.find("Till::operator bool"), std::string::npos) << r.out;
    EXPECT_EQ(r.out.find("operator=="), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("operatorHelper"), std::string::npos) << r.out;
}

} // namespace
} // namespace ulsp::test
