// A write that would leave the code naming nothing, or rename what it cannot
// prove, is refused and lists where: `rename` over candidate and unexplained
// uses, `edit_symbol` over the uses of a name it takes away. `keep` and
// `allow_heuristic` are the caller's word for each of them.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <utility>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& r, std::string_view text) {
    return r.text.find(text) != std::string::npos;
}

class EngineMcpWriteGuard : public ulsp::test::McpFixture {
protected:
    /// `open_store` on a value nothing types, which may be the module: a guess at best.
    void SetUp() override {
        spit(repo() / "pkg/late.py", "def late(plugin):\n    return plugin.open_store()\n");
        spit(repo() / "pkg/names.py", "FACTORY = \"pkg.store.open_store\"\n");
        spit(repo() / "pkg/boxes.py",
             "class Gate:\n    def shut(self):\n        return 1\n\n\n"
             "class Box:\n    def __init__(self):\n        self.gate = Gate()\n\n"
             "    def use(self):\n        self.gate.shut()\n");
        spit(repo() / "pkg/fakes.py", "def fake(box, gate):\n    box.gate = gate\n");
        spit(repo() / "pkg/fences.py", "class Fence:\n    def shut(self):\n        return 2\n\n"
                                       "    def paint(self):\n        return 3\n");
        spit(repo() / "pkg/rooms.py",
             "class Door:\n    def latch(self):\n        return 1\n\n\n"
             "class Room:\n    def __init__(self):\n        self.door = Door()\n\n"
             "    def use(self):\n        self.door.latch()\n");
        spit(repo() / "pkg/lamps.py",
             "class Lamp:\n    def glow(self):\n        return 1\n\n"
             "    def dim(self):\n        return 2\n\n\nprint(getattr(Lamp(), \"glow\")())\n");
        start();
    }

    std::string late() { return slurp(repo() / "pkg/late.py"); }

    std::string service() { return slurp(repo() / "pkg/service.py"); }
};

TEST_F(EngineMcpWriteGuard, RenameRefusesWhileAUseIsNotProven) {
    const std::string before = service();
    const auto r =
        call("rename", R"({"handle":"open_store","new_name":"make_store","apply":true})");
    EXPECT_FALSE(r.is_error) << r.text;
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_TRUE(has(r, "- pkg/late.py:2  return plugin.open_store()\n")) << r.text;
    EXPECT_TRUE(has(r, "nothing was written")) << r.text;
    EXPECT_TRUE(has(r, "fix: ")) << r.text;
    EXPECT_TRUE(has(r, R"("keep":["pkg/late.py:2"])")) << r.text;
    EXPECT_EQ(service(), before);
}

TEST_F(EngineMcpWriteGuard, APreviewShowsTheDiffAndWhatApplyWouldRefuse) {
    const std::string before = service();
    const auto r = call("rename", R"({"handle":"open_store","new_name":"make_store"})");
    EXPECT_TRUE(r.text.starts_with("status: preview\n")) << r.text;
    EXPECT_TRUE(has(r, "+    store = store or make_store()")) << r.text;
    EXPECT_TRUE(has(r, "- pkg/late.py:2  return plugin.open_store()\n")) << r.text;
    EXPECT_FALSE(has(r, "+    return plugin.make_store()")) << r.text;
    EXPECT_TRUE(has(r, "apply is refused")) << r.text;
    EXPECT_EQ(service(), before);
}

TEST_F(EngineMcpWriteGuard, AStringThatSpellsTheNameIsShownAndDoesNotRefuse) {
    const auto r = call(
        "rename",
        R"({"handle":"open_store","new_name":"make_store","keep":["pkg/late.py:2"],"apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_TRUE(has(r, "- pkg/names.py:1  FACTORY = \"pkg.store.open_store\"\n")) << r.text;
    EXPECT_NE(service().find("store or make_store()"), std::string::npos) << service();
    EXPECT_NE(late().find("plugin.open_store()"), std::string::npos) << "kept as it is";
}

// `getattr(Lamp(), "glow")` finds nothing once the method is gone.
TEST_F(EngineMcpWriteGuard, ADeletionShowsTheStringsThatSpellTheName) {
    const auto r = call("edit_symbol", R"({"handle":"Lamp.glow","op":"delete","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_TRUE(has(r, "strings that spell the name, which may look it up (1):\n"
                       "- pkg/lamps.py:9  print(getattr(Lamp(), \"glow\")())\n"))
        << r.text;
}

TEST_F(EngineMcpWriteGuard, KeepTakesADirectoryAndAllowHeuristicRenamesTheRest) {
    const auto kept =
        call("rename", R"({"handle":"open_store","new_name":"make_store","keep":["pkg/"]})");
    EXPECT_FALSE(has(kept, "apply is refused")) << kept.text;
    const auto all = call(
        "rename",
        R"({"handle":"open_store","new_name":"make_store","allow_heuristic":true,"apply":true})");
    EXPECT_TRUE(all.text.starts_with("status: applied\n")) << all.text;
    EXPECT_NE(late().find("plugin.make_store()"), std::string::npos) << late();
}

TEST_F(EngineMcpWriteGuard, RenameRefusesOnACandidateReference) {
    const std::string before = service();
    const auto r = call("rename", R"({"handle":"Store.get","new_name":"fetch","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_TRUE(has(r, "- pkg/service.py:6  return store.get(\"k\")\n")) << r.text;
    EXPECT_EQ(service(), before);
    const auto allowed =
        call("rename", R"({"handle":"Store.get","new_name":"fetch","allow_heuristic":true})");
    EXPECT_TRUE(allowed.text.starts_with("status: preview\n")) << allowed.text;
    EXPECT_TRUE(has(allowed, "+    return store.fetch(\"k\")")) << allowed.text;
}

// Another file puts something else into the field, on an object of no known class. An edge counts
// that for nothing; who writes is told of it.
TEST_F(EngineMcpWriteGuard, RenameRefusesOnAFieldThatAnotherFileWrites) {
    const auto proven = call("rename", R"({"handle":"Door.latch","new_name":"bolt"})");
    EXPECT_TRUE(has(proven, "+        self.door.bolt()")) << proven.text;
    EXPECT_FALSE(has(proven, "apply is refused")) << proven.text;

    const std::string before = slurp(repo() / "pkg/boxes.py");
    const auto r = call("rename", R"({"handle":"Gate.shut","new_name":"bolt","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_TRUE(has(r, "- pkg/boxes.py:11  self.gate.shut()")) << r.text;
    EXPECT_EQ(slurp(repo() / "pkg/boxes.py"), before);
}

// What it puts there may be a Fence as well.
TEST_F(EngineMcpWriteGuard, AWriteOfAnotherOfTheNameAsksOfThatFieldToo) {
    const std::string before = slurp(repo() / "pkg/fences.py");
    const auto renamed =
        call("rename", R"({"handle":"Fence.shut","new_name":"bolt","apply":true})");
    EXPECT_TRUE(renamed.text.starts_with("status: refused\n")) << renamed.text;
    EXPECT_TRUE(has(renamed, "- pkg/boxes.py:11  self.gate.shut()\n")) << renamed.text;
    const auto cut = call("edit_symbol", R"({"handle":"Fence.shut","op":"delete","apply":true})");
    EXPECT_TRUE(cut.text.starts_with("status: refused\n")) << cut.text;
    EXPECT_TRUE(has(cut, "- pkg/boxes.py:11  self.gate.shut()  (uncertain)\n")) << cut.text;
    EXPECT_EQ(slurp(repo() / "pkg/fences.py"), before);
    const auto kept = call(
        "rename",
        R"({"handle":"Fence.shut","new_name":"bolt","keep":["pkg/boxes.py:11"],"apply":true})");
    EXPECT_TRUE(kept.text.starts_with("status: applied\n")) << kept.text;
}

TEST_F(EngineMcpWriteGuard, ADeleteRefusesWhileTheNameIsUsed) {
    const std::string before = slurp(repo() / "pkg/store.py");
    const auto preview = call("edit_symbol", R"({"handle":"open_store","op":"delete"})");
    EXPECT_TRUE(preview.text.starts_with("status: preview\n")) << preview.text;
    EXPECT_TRUE(has(preview, "-def open_store():")) << preview.text;
    EXPECT_TRUE(has(preview, "- pkg/service.py:5  store = store or open_store()\n"))
        << preview.text;
    EXPECT_TRUE(has(preview, "apply is refused")) << preview.text;
    const auto r = call("edit_symbol", R"({"handle":"open_store","op":"delete","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_TRUE(has(r, "- pkg/service.py:5  ")) << r.text;
    EXPECT_TRUE(has(r, "- pkg/late.py:2  return plugin.open_store()  (uncertain)\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "pkg/store.py"), before);
    const auto kept = call(
        "edit_symbol",
        R"({"handle":"open_store","op":"delete","keep":["pkg/service.py","pkg/late.py:2"],"apply":true})");
    EXPECT_TRUE(kept.text.starts_with("status: applied\n")) << kept.text;
}

TEST_F(EngineMcpWriteGuard, AnEditThatKeepsTheNameAsksNothing) {
    const auto body = call(
        "edit_symbol",
        R"({"handle":"open_store","op":"replace_body","text":"def open_store():\n    return Store()  # one","apply":true})");
    EXPECT_TRUE(body.text.starts_with("status: applied\n")) << body.text;
}

TEST_F(EngineMcpWriteGuard, ABodyThatDeclaresAnotherNameIsADelete) {
    const auto r = call(
        "edit_symbol",
        R"j({"handle":"open_store","op":"replace_body","text":"def make_store():\n    return Store()","apply":true})j");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_TRUE(has(r, "pkg/service.py:5")) << r.text;
}

class EngineMcpDefaultExport : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "web/store.js", "export default function openShop(n) {\n  return n;\n}\n");
        spit(repo() / "web/same.js", "import openShop from './store';\nopenShop(1);\n");
        spit(repo() / "web/boot.js", "import make from './store';\nmake(1);\n");
        start();
    }
};

// What `relations` says of an import beside a proven caller, `rename` says too.
TEST_F(EngineMcpDefaultExport, AnImportByTheNameItselfIsNoOtherName) {
    const auto r = call("rename", R"({"handle":"openShop","new_name":"openStall","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "web/same.js"), "import openStall from './store';\nopenStall(1);\n");
    EXPECT_TRUE(has(r, "imported under another name, which stays (1):\n- web/boot.js:1")) << r.text;
}

/// Names that a question finds without their case and separators.
class EngineMcpWriteByName : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "desk/a.py", "def load():\n    return 1\n\n\ndef order_total():\n"
                                   "    return 2\n");
        spit(repo() / "desk/b.py", kClass);
        spit(repo() / "desk/main.py", kMain);
        start();
    }

    static constexpr auto kClass = "class Load:\n    x = 1\n";
    static constexpr auto kMain = "class Till:\n    def open(self):\n        return 1\n\n\n"
                                  "def go():\n    till = Till()\n    return till.open()\n";
};

// The function is gone after the first call, and the second one took the class for it.
TEST_F(EngineMcpWriteByName, ADeleteSentTwiceDeletesOnce) {
    const std::string gone = R"({"handle":"load","op":"delete","apply":true})";
    const auto first = call("edit_symbol", gone);
    EXPECT_TRUE(first.text.starts_with("status: applied\n")) << first.text;
    const auto second = call("edit_symbol", gone);
    EXPECT_TRUE(second.text.starts_with("status: not_found\n")) << second.text;
    EXPECT_TRUE(has(second, "Load (desk/b.py:1)")) << second.text;
    EXPECT_EQ(slurp(repo() / "desk/b.py"), kClass);
    for (const auto& next : second.next()) { // of the near one a preview, and never the write
        EXPECT_EQ(next.arguments.find("apply"), std::string::npos) << second.text;
    }
}

// The one in the file was not among the nearest, for another file has one of that name: what was
// offered would have deleted that.
TEST_F(EngineMcpWriteByName, ANameCutShortOffersWhatItIsTheEndOf) {
    const std::string shop = "class Shop:\n    class Booth:\n        def shut(self):\n"
                             "            return 1\n\n        def open(self):\n"
                             "            return 2\n";
    write_file("desk/c.py", shop);
    write_file("desk/d.py", shop);
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r =
        call("edit_symbol", R"({"handle":"desk/d.py:Booth.shut","op":"delete","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: not_found\n")) << r.text;
    EXPECT_TRUE(has(r, "- method Shop.Booth.shut (desk/d.py:3) #")) << r.text;
    EXPECT_FALSE(has(r, "desk/c.py")) << r.text;
    ASSERT_EQ(r.next().size(), 1U) << r.text;
    const auto preview = call("edit_symbol", r.next().front().arguments);
    EXPECT_TRUE(preview.text.starts_with("status: preview\n")) << preview.text;
    EXPECT_TRUE(has(preview, "--- a/desk/d.py\n")) << preview.text;
    EXPECT_EQ(slurp(repo() / "desk/d.py"), shop);
}

// `till` is a variable of the function: `Till` is another name, and so is `orderTotal`.
TEST_F(EngineMcpWriteByName, ANameInAnotherSpellingIsNotTaken) {
    for (const std::string more : {"", R"(,"apply":true)"}) {
        for (const auto& [handle, near] : {std::pair{"till", "Till (desk/main.py:1)"},
                                           std::pair{"orderTotal", "order_total (desk/a.py:5)"}}) {
            const auto r = call("rename", std::string(R"({"handle":")") + handle +
                                              R"(","new_name":"register")" + more + "}");
            EXPECT_TRUE(r.text.starts_with("status: not_found\n")) << r.text;
            EXPECT_TRUE(has(r, near)) << r.text;
        }
    }
    EXPECT_EQ(slurp(repo() / "desk/main.py"), kMain);
    // A question does find it.
    const auto read = call("symbol", R"({"handle":"orderTotal"})");
    EXPECT_TRUE(has(read, "order_total")) << read.text;
}

} // namespace
