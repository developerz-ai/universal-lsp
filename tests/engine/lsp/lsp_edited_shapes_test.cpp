// A comment that nobody has saved yet changes no rename: below the code every place stays where the
// index has it, above it none does. What reads the index for a file that an editor shows, or leaves
// that file out, renames a half or refuses without a reason.
#include "lsp_unsaved_fixture.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

struct Shape {
    std::string name;
    std::map<std::string, std::string> files;
    std::string path; // where the name stands that is renamed, for the first time
    std::string word;
    std::string new_name;
    bool written = true; // else refused

    friend std::ostream& operator<<(std::ostream& out, const Shape& shape) {
        return out << shape.name;
    }
};

class LspEditedShape : public LspBuffers, public testing::WithParamInterface<Shape> {
protected:
    void SetUp() override { show(GetParam().files); }

    static std::string comment_in(std::string_view path) {
        for (const std::string_view end : {".ex", ".rb", ".py", ".gd"}) {
            if (path.ends_with(end)) {
                return "# said\n";
            }
        }
        return path.ends_with(".lua") ? "-- said\n" : "// said\n";
    }

    /// What is written, each line of `moved` as it was without the one that is new there.
    std::vector<Loc> answer(const std::string& moved = {}) {
        auto edits = renamed(spot(GetParam().path, GetParam().word), GetParam().new_name);
        auto out = edits.value_or(std::vector<Loc>{});
        for (auto& [path, line, character] : out) {
            line -= path == moved ? 1U : 0U;
        }
        return out;
    }
};

TEST_P(LspEditedShape, IsRenamedAsItWasSaved) {
    const auto saved = answer();
    ASSERT_EQ(!saved.empty(), GetParam().written);
    for (const auto& [path, text] : GetParam().files) {
        SCOPED_TRACE(path);
        const auto comment = comment_in(path);
        edit(path, text, text + comment);
        EXPECT_EQ(answer(), saved) << "below";
        edit(path, text + comment, text);
        const auto top = text.starts_with("<?php\n") ? std::string_view("<?php\n").size() : 0;
        const auto shifted = text.substr(0, top) + comment + text.substr(top);
        edit(path, text, shifted);
        EXPECT_EQ(answer(path), saved) << "above";
        edit(path, shifted, text);
    }
}

INSTANTIATE_TEST_SUITE_P(
    Each, LspEditedShape,
    testing::Values(
        Shape{"PhpTypeBesideItsNameInAnotherCase",
              {{"src/Till.php", "<?php\nnamespace Shop;\nclass Till {}\n"},
               {"src/Rule.php", "<?php\nnamespace Shop;\n// not namespace\\TILL\nclass Rule {\n"
                                "    public static function till() { return new Till(); }\n}\n"}},
              "src/Till.php",
              "Till",
              "Box"},
        Shape{"PhpTypeWrittenInAnotherCase",
              {{"src/Till.php", "<?php\nnamespace Shop;\nclass Till {}\n"},
               {"src/Use.php", "<?php\nnamespace Shop;\nfunction run() { return new TILL(); }\n"}},
              "src/Till.php",
              "Till",
              "Box",
              false},
        Shape{"PhpFunctionBesideAConstant",
              {{"src/a.php", "<?php\nfunction area() { return 1; }\n"},
               {"src/b.php", "<?php\nconst AREA = 2;\nfunction run() { return area() + AREA; }\n"}},
              "src/a.php",
              "area",
              "size"},
        Shape{"ElixirDelegate",
              {{"lib/till.ex", "defmodule Till do\n  def open(x), do: x\nend\n"},
               {"lib/shop.ex", "defmodule Shop do\n  defdelegate open(x), to: Till\n"
                               "  def run(), do: open(1)\nend\n"}},
              "lib/till.ex",
              "open",
              "start"},
        Shape{"ElixirDelegateFromItsOwnEnd",
              {{"lib/till.ex", "defmodule Till do\n  def open(x), do: x\nend\n"},
               {"lib/shop.ex", "defmodule Shop do\n  defdelegate open(x), to: Till\n"
                               "  def run(), do: open(1)\nend\n"}},
              "lib/shop.ex",
              "open",
              "start"},
        Shape{"ElixirDelegateToALibrary",
              {{"lib/shop.ex", "defmodule Shop do\n  defdelegate upcase(x), to: String\nend\n"}},
              "lib/shop.ex",
              "upcase",
              "big",
              false},
        Shape{
            "GoNameThatOtherPackagesSeeNoLonger",
            {{"go.mod", "module m\n\ngo 1.22\n"},
             {"store/a.go", "package store\n\nfunc Load() {}\n"},
             {"desk/b.go", "package desk\n\nimport \"m/store\"\n\nfunc run() { store.Load() }\n"}},
            "store/a.go",
            "Load",
            "load",
            false},
        Shape{"PythonNameOfAClassAlone",
              {{"a.py", "class Till:\n    def load(self):\n        return 1\n\n"
                        "    def run(self):\n        return self.load()\n"}},
              "a.py",
              "load",
              "__load"},
        Shape{"PythonNameOfAClassAloneThatIsUsedOutside",
              {{"a.py", "class Till:\n    def load(self):\n        return 1\n"},
               {"b.py", "from a import Till\nTill().load()\n"}},
              "a.py",
              "load",
              "__load",
              false},
        Shape{"RubyWordOfTwoMethods",
              {{"lib/cart.rb", "class Cart\n  def total\n    1\n  end\nend\n"},
               {"lib/shop.rb", "class Shop\n  delegate :total, to: :cart\n  def cart\n"
                               "    Cart.new\n  end\n  def run\n    total\n  end\nend\n"}},
              "lib/cart.rb",
              "total",
              "sum",
              false},
        Shape{"SwiftPropertyOfAPlainType",
              {{"Till.swift", "struct Till {\n    var description = 0\n}\n"}},
              "Till.swift",
              "description",
              "detail"},
        Shape{"TypeScriptMethodOfItsShape",
              {{"a.ts", "export interface Till { open(): number }\n"
                        "export function run(t: Till) { return t.open() }\n"},
               {"b.ts", "import { run } from './a'\nexport class Box {\n  open() { return 1 }\n}\n"
                        "run(new Box())\n"}},
              "a.ts",
              "open",
              "start",
              false},
        Shape{"TypeScriptMethodOfAShapeWithAnotherThatMayBeMissing",
              {{"a.ts", "export interface Till { open(): number; shut?(): void }\n"
                        "export function run(t: Till) { return t.open() }\n"},
               {"b.ts", "import { run } from './a'\nexport class Box {\n  open() { return 1 }\n}\n"
                        "run(new Box())\n"}},
              "a.ts",
              "open",
              "start",
              false},
        Shape{"CppMemberOfAHeader",
              {{"till.hpp", "struct Till {\n    int open();\n};\n"},
               {"till.cpp", "#include \"till.hpp\"\nint Till::open() { return 1; }\n"}},
              "till.hpp",
              "open",
              "start"}),
    [](const auto& shape) { return shape.param.name; });

} // namespace
} // namespace ulsp::test
