// `ulsp map --mode unreferenced`: a definition is on the list when nothing can be seen to use it.
#include "cli_fixture.hpp"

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

} // namespace
} // namespace ulsp::test
