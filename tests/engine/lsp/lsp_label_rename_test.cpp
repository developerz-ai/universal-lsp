// A rename of a parameter and the calls that name it: `total(items=all)`, in any file. Each
// is edited where it is proven to be of that function, and none is left behind in silence.
#include "lsp_navigation_fixture.hpp"

#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

struct Program {
    std::string name;
    std::string language;
    /// The first is open, and `|` in it is the cursor.
    std::vector<std::pair<std::string, std::string>> files;
    /// `path:line`, 1-based, an entry for each edit; or what the refusal names.
    std::vector<std::string> edits;
    std::string refused{};
};

void PrintTo(const Program& p, std::ostream* out) {
    *out << p.name;
}

const std::vector<Program>& programs() {
    static const std::vector<Program> kPrograms{
        // Ruby: a method of no class has no edge from another file, and the call named no
        // method that the search knew: both were left behind.
        {"RubyMethodCalledFromAnotherFile",
         "ruby",
         {{"r1/bill.rb", "def bill_all(|price:)\n  price\nend\n"},
          {"r1/use.rb", "def use_bill\n  bill_all(price: 3)\n  bill_all :price => 4\nend\n"}},
         {},
         "r1/use.rb:2"},
        {"RubyConstructor",
         "ruby",
         {{"r2/crate.rb",
           "class CrateOne\n  def initialize(|price: 1)\n    @p = price\n  end\nend\n"},
          {"r2/use.rb", "require_relative \"crate\"\n\ndef use_crate\n"
                        "  CrateOne.new(price: 3)\nend\n"}},
         {"r2/crate.rb:2", "r2/crate.rb:3", "r2/use.rb:4"}},
        // The one class of the name here is no proof that no gem has another.
        {"RubyConstructorOfAClassNothingRequires",
         "ruby",
         {{"r9/crate.rb",
           "class CrateNine\n  def initialize(|price: 1)\n    @p = price\n  end\nend\n"},
          {"r9/use.rb", "def use_crate\n  CrateNine.new(price: 3)\nend\n"}},
         {},
         "r9/use.rb:2"},
        {"RubyConstructorOfAnUnknownClass",
         "ruby",
         {{"r3/crate.rb",
           "class CrateTwo\n  def initialize(|price: 1)\n    @p = price\n  end\nend\n"
           "def make(kind)\n  kind.new(price: 3)\nend\n"}},
         {},
         "r3/crate.rb:7"},
        {"RubyConstructorOfASubclass",
         "ruby",
         {{"r4/crate.rb",
           "class CrateThree\n  def initialize(|price: 1)\n    @p = price\n  end\nend\n"
           "class SmallCrate < CrateThree\nend\nSmallCrate.new(price: 3)\n"}},
         {},
         "r4/crate.rb:8"},
        // No scopes are read of a template.
        {"RubyCallInAView",
         "ruby",
         {{"r5/bill.rb", "def bill_view(|price:)\n  price\nend\n"},
          {"r5/show.html.erb", "<p>x</p>\n<%= bill_view(price: 3) %>\n"}},
         {},
         "r5/show.html.erb:2"},
        // `Cart(size=1)` is of the constructor, whose parameter keeps its name.
        {"PythonMethodBesideAConstructor",
         "python",
         {{"p1/crate.py", "class Crate:\n    def __init__(self, size):\n        self.s = size\n\n"
                          "    def grow(self, |size):\n        return size\n\n\nCrate(size=1)\n"}},
         {"p1/crate.py:5", "p1/crate.py:6"}},
        {"PythonFunctionHandedOn",
         "python",
         {{"p2/bill.py", "def bill(|price):\n    return price\n"},
          {"p2/use.py", "import functools\n\nfrom p2.bill import bill\n\n"
                        "later = functools.partial(bill, price=3)\n"}},
         {},
         "p2/use.py:5"},
        {"PythonTask",
         "python",
         {{"p3/bill.py", "@task\ndef bill(|price):\n    return price\n\n\nbill.delay(price=3)\n"}},
         {},
         "p3/bill.py:6"},
        {"PythonInheritedConstructor",
         "python",
         {{"p4/crate.py",
           "class Crate:\n    def __init__(self, |size):\n        self.s = size\n\n\n"
           "class Small(Crate):\n    pass\n\n\nSmall(size=1)\n"}},
         {},
         "p4/crate.py:10"},
        // Whoever holds a `Crate` may hold a `Small`, whose `grow` knows no other label.
        {"PythonOverride",
         "python",
         {{"p5/crate.py", "class Crate:\n    def grow(self, |size):\n        return size\n\n\n"
                          "class Small(Crate):\n    def grow(self, size):\n        return 1\n\n\n"
                          "def use(c: Crate):\n    c.grow(size=1)\n"}},
         {},
         "p5/crate.py:12"},
        {"KotlinOverride",
         "kotlin",
         {{"k1/crate.kt", "open class Crate { open fun grow(|size: Int) = size }\n"
                          "class Small : Crate() { override fun grow(size: Int) = size }\n"
                          "fun use(c: Crate, s: Small) {\n  c.grow(size = 1)\n"
                          "  s.grow(size = 2)\n}\n"}},
         {},
         "k1/crate.kt:4"},
        {"KotlinPrimaryConstructor",
         "kotlin",
         {{"k2/crate.kt", "class PlainCrate(|weight: Int) {\n  val w = weight\n}\n"
                          "fun use() { PlainCrate(weight = 2) }\n"}},
         {"k2/crate.kt:1", "k2/crate.kt:2", "k2/crate.kt:4"}},
        {"CsharpTargetTypedNew",
         "csharp",
         {{"c1/Crate.cs", "class Crate {\n  public Crate(int |weight) { }\n}\n"
                          "class Use { void F() { Crate b = new(weight: 3); } }\n"}},
         {},
         "c1/Crate.cs:4"},
        // Another function's label says nothing of this one's.
        // The class is made from a value, in a file that never names it.
        {"RubyConstructorOfAnUnknownClassElsewhere",
         "ruby",
         {{"r6/crate.rb",
           "class CrateFour\n  def initialize(|price: 1)\n    @p = price\n  end\nend\n"},
          {"r6/make.rb", "def make_four(kind)\n  kind.new(price: 3)\nend\n"}},
         {},
         "r6/make.rb:2"},
        {"PythonConstructorOfAnUnknownClassElsewhere",
         "python",
         {{"p7/crate.py", "class CrateSeven:\n    def __init__(self, |price):\n"
                          "        self.p = price\n"},
          {"p7/make.py", "def make_seven(kind):\n    return kind(price=3)\n"}},
         {},
         "p7/make.py:2"},
        {"PythonConstructorHeldByAField",
         "python",
         {{"p12/crate.py", "class CrateTwelve:\n    def __init__(self, |price):\n"
                           "        self.p = price\n"},
          {"p12/make.py", "class Maker:\n    crate_class = None\n\n    def go(self):\n"
                          "        return self.crate_class(price=3)\n"}},
         {},
         "p12/make.py:5"},
        {"CSharpConstructorWithoutItsName",
         "csharp",
         {{"c7/Crate.cs",
           "class CrateSeven { public CrateSeven(int |price) { P = price; } int P; }\n"
           "class Shelf { public static void Take(CrateSeven c) {} }\n"},
          {"c7/Use.cs", "class Use { void F() { Shelf.Take(new(price: 3)); } }\n"}},
         {},
         "c7/Use.cs:1"},
        // The label stands in a table, here or where nobody sees it.
        {"RubyTableHandedOn",
         "ruby",
         {{"r8/bill.rb", "def bill_eight(|price:)\n  price\nend\n"},
          {"r8/use.rb", "def use_eight(opts)\n  bill_eight(**opts)\nend\n"}},
         {},
         "r8/use.rb:2"},
        {"PythonTableHandedOn",
         "python",
         {{"p9/bill.py", "def bill_nine(|price):\n    return price\n"},
          {"p9/use.py",
           "from p9.bill import bill_nine\n\nopts = {'price': 3}\nbill_nine(**opts)\n"}},
         {},
         "p9/use.py:4"},
        {"PythonClassOutOfATable",
         "python",
         {{"p10/crate.py", "class CrateTen:\n    def __init__(self, |price):\n"
                           "        self.p = price\n"},
          {"p10/make.py", "def make_ten(kinds, name):\n    return kinds[name](price=3)\n"}},
         {},
         "p10/make.py:2"},
        // `total(price:)` hands on the variable `price` by the label of its name.
        {"RubyLabelWithoutAValue",
         "ruby",
         {{"r10/bill.rb", "def bill_ten(|price:, tax: 1) = price * tax\n"
                          "def use_ten(price) = bill_ten(price:)\nbill_ten(price: 4)\n"}},
         {"r10/bill.rb:1", "r10/bill.rb:1", "r10/bill.rb:2", "r10/bill.rb:3"}},
        {"RubyLabelWithoutAValueOfAConstructor",
         "ruby",
         {{"r11/crate.rb",
           "class CrateEleven\n  def initialize(|price:)\n    @p = price\n  end\nend\n"
           "def make_eleven(price) = CrateEleven.new(price:)\n"}},
         {"r11/crate.rb:2", "r11/crate.rb:3", "r11/crate.rb:6"}},
        {"RubyLabelWithoutAValueInAnotherFile",
         "ruby",
         {{"r12/bill.rb", "def bill_twelve(|price:) = price\n"},
          {"r12/use.rb", "def use_twelve(price)\n  bill_twelve(price:)\nend\n"}},
         {},
         "r12/use.rb:2"},
        {"RubyLabelWithoutAValueOfAnother",
         "ruby",
         {{"r13/bill.rb", "def bill_thirteen(|price:) = price\n"
                          "def use_thirteen(price, other) = other.call(price:)\n"}},
         {"r13/bill.rb:1", "r13/bill.rb:1"}},
        // A package hands the function on under a second name.
        {"PythonByTheNameThatAPackageGives",
         "python",
         {{"p13/bill.py", "def bill_thirteen(|price):\n    return price\n"},
          {"p13/__init__.py", "from .bill import bill_thirteen as pay, bill_thirteen\n"},
          {"p13_use.py", "from p13 import pay\n\npay(price=2)\n"}},
         {"p13/bill.py:1", "p13/bill.py:2", "p13_use.py:3"}},
        // Counter-examples: calls of what the file does name.
        {"ATableForAnotherFunction",
         "python",
         {{"p11/bill.py", "def bill_eleven(|price):\n    return price\n"},
          {"p11/use.py", "from p11.bill import bill_eleven\n\n\ndef other(**all):\n"
                         "    return {**all}\n\n\nother(**{'price': 3})\n"
                         "bill_eleven({**{'a': 1}})\n"}},
         {"p11/bill.py:1", "p11/bill.py:2"}},
        {"LabelsOfOthersElsewhere",
         "ruby",
         {{"r7/crate.rb",
           "class CrateFive\n  def initialize(|price: 1)\n    @p = price\n  end\nend\n"},
          {"r7/other.rb", "class Other\n  def initialize(price: 1); end\nend\n"
                          "Other.new(price: 3)\nsell_it(price: 4)\n"}},
         {"r7/crate.rb:2", "r7/crate.rb:3"}},
        {"PythonLabelsOfOthersElsewhere",
         "python",
         {{"p8/crate.py", "class CrateEight:\n    def __init__(self, |price):\n"
                          "        self.p = price\n"},
          {"p8/other.py", "from shop import sell\n\n\ndef other(price):\n    return price\n\n\n"
                          "other(price=3)\nsell(price=4)\n"}},
         {"p8/crate.py:2", "p8/crate.py:3"}},
        {"AnotherFunctionsLabel",
         "python",
         {{"p6/bill.py", "def bill(|price):\n    return price\n\n\ndef other(price):\n"
                         "    return price\n\n\nbill(price=1)\nother(price=2)\n"
                         "unknown(price=3)\n"}},
         {"p6/bill.py:1", "p6/bill.py:2", "p6/bill.py:9"}},
    };
    return kPrograms;
}

class LspLabelRename : public LspNavigation, public testing::WithParamInterface<Program> {
protected:
    void SetUp() override {
        for (auto [path, text] : GetParam().files) {
            if (const auto cursor = text.find('|'); cursor != std::string::npos) {
                text.erase(cursor, 1);
            }
            spit(repo() / path, text);
        }
        LspNavigation::SetUp();
    }
};

TEST_P(LspLabelRename, EditsTheProvenCallsOrRefuses) {
    const Program& p = GetParam();
    auto [path, text] = p.files.front();
    const auto cursor = text.find('|');
    const auto line = text.rfind('\n', cursor) + 1; // npos + 1 is 0
    const auto row = static_cast<std::uint32_t>(std::ranges::count(text.substr(0, cursor), '\n'));
    text.erase(cursor, 1);
    open(uri(path), text, p.language);
    std::string params = at(uri(path), row, static_cast<std::uint32_t>(cursor - line));
    params.pop_back();
    const auto reply = request("textDocument/rename", params + R"(,"newName":"fresh"})");
    if (!p.refused.empty()) {
        EXPECT_NE(reply.error(), 0) << dump(reply);
        EXPECT_NE(reply.message().find(p.refused), std::string::npos) << reply.message();
        return;
    }
    ASSERT_EQ(reply.error(), 0) << reply.message();
    std::vector<std::string> edits;
    for (const auto& [file, row_of, column] : edited_places(reply)) {
        edits.push_back(file + ":" + std::to_string(row_of + 1));
    }
    std::ranges::sort(edits);
    EXPECT_EQ(edits, p.edits) << dump(reply);
}

INSTANTIATE_TEST_SUITE_P(Programs, LspLabelRename, testing::ValuesIn(programs()),
                         [](const auto& test) { return test.param.name; });

class LspLabelWithoutAValue : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "bay/bill.rb", kText);
        LspNavigation::SetUp();
        open(uri("bay/bill.rb"), kText, "ruby");
    }

    static constexpr const char* kText =
        "def bill(price:) = price\ndef use(price) = bill(price:)\n";
};

// The variable keeps its name, and stands behind the new label.
TEST_F(LspLabelWithoutAValue, GetsTheVariableForItsValue) {
    auto params = at(uri("bay/bill.rb"), 0, 9);
    params.pop_back();
    const auto reply = request("textDocument/rename", params + R"(,"newName":"fresh"})");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    std::vector<std::string> writes;
    for (const auto& edit :
         reply.result().require("changes").require(uri("bay/bill.rb")).elements()) {
        const auto range = edit.require("range");
        if (range.require("start").require("line").as_uint32() == 1) {
            const auto from = range.require("start").require("character").as_uint32();
            const auto to = range.require("end").require("character").as_uint32();
            writes.push_back(std::to_string(from) + "-" + std::to_string(to) + " " +
                             std::string(edit.require("newText").as_string()));
        }
    }
    EXPECT_EQ(writes, std::vector<std::string>{"22-28 fresh: price"});
}

} // namespace
} // namespace ulsp::test
