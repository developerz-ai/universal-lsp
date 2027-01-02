// `a::b` is of `a` in the languages that join a path by the sign (extract::joins_a_path). Where it
// gives a type, puts an element before a list or ends a label, what stands behind it is a use like
// any other, and what stands in front has nothing of it.
#include "edge_cases.hpp"

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class TwoColons : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(TwoColons, AreAPathWhereTheLanguageSaysSo) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// `text` of `file` uses `to` in `from`.
EdgeCase use(const char* what, const std::string& file, const std::string& text,
             const std::string& from, const std::string& to,
             const std::string& expected = "certain") {
    return {what, {{file, text}}, file + from, file + ":" + to, expected};
}

const std::string kHaskell = "module Shop where\ndata Till = Till Int\n"
                             "shut :: Till -> Int\nshut (Till n) = n\n"
                             "data Row = Row { side :: Till }\n";
const std::string kJulia = "struct Till\n    n::Int\nend\nstruct Row\n    till::Till\nend\n"
                           "shut(t::Till) = 1\nfunction open(::Till, n)\n    n\nend\n";

INSTANTIATE_TEST_SUITE_P(
    GiveAType, TwoColons,
    ::testing::Values(
        use("the first of a signature", "Shop.hs", kHaskell, "", "Till"),
        use("that of a field", "Shop.hs", kHaskell, ":Row.side", "Till"),
        use("that of a parameter", "shop.jl", kJulia, ":shut", "Till"),
        use("of one without a name", "shop.jl", kJulia, ":open", "Till"),
        use("that of a struct's field", "shop.jl", kJulia, ":Row.till", "Till"),
        use("that of a record's", "shop.erl",
            "-module(shop).\n-type row() :: integer().\n-record(till, {r :: row()}).\n", ":till.r",
            "row")));

INSTANTIATE_TEST_SUITE_P(
    StandBetweenTwo, TwoColons,
    ::testing::Values(
        use("an element and a list of OCaml", "shop.ml",
            "let rest y = [y]\nlet all a b = a :: rest b\n", ":all", "rest"),
        use("one of Elm", "Shop.elm",
            "module Shop exposing (..)\nrest y = [y]\nall a b = a :: rest b\n", ":all", "rest"),
        use("one of Scala", "Shop.scala",
            "object Shop {\n  def rest(n: Int): List[Int] = Nil\n"
            "  def all(a: Int) = a::rest(a)\n}\n",
            ":Shop.all", "Shop.rest"),
        use("two lists of it", "Shop.scala",
            "object Shop {\n  def rest(n: Int): List[Int] = Nil\n"
            "  def all(a: Int) = List(a) ::: rest(a)\n}\n",
            ":Shop.all", "Shop.rest"),
        use("the ends of a slice of Python", "shop.py",
            "STEP = 2\n\n\ndef all(rows, first):\n    return rows[first::STEP]\n", ":all", "STEP"),
        use("no first one", "shop.py", "STEP = 2\n\n\ndef all(rows):\n    return rows[::STEP]\n",
            ":all", "STEP"),
        use("a target and what it is made of", "Makefile", "all:: build\n\techo\nbuild:\n\techo\n",
            ":all", "build"),
        use("a label of Lua and a statement", "shop.lua",
            "local function shut() end\nlocal function all()\n  ::top::\n  shut()\nend\n", ":all",
            "shut")));

const std::string kElixir = "defmodule Shop do\n  def size(x), do: x\n  def byte(x), do: x\n  ";

INSTANTIATE_TEST_SUITE_P(
    SayHowLongAPartIs, TwoColons,
    ::testing::Values(use("its size is no call", "shop.ex",
                          kElixir + "def all(x), do: <<x::size(8)>>\nend\n", ":Shop.all",
                          "Shop.size", "none"),
                      use("nor behind what it holds", "shop.ex",
                          kElixir + "def all(<<x::binary-size(8)-unit(2)>>), do: x\nend\n",
                          ":Shop.all", "Shop.size", "none"),
                      use("nor before it", "shop.ex",
                          kElixir + "def all(x), do: <<x::size(8)-little-signed-integer>>\nend\n",
                          ":Shop.all", "Shop.size", "none"),
                      use("what tells it may be one", "shop.ex",
                          kElixir + "def all(x), do: <<x::binary-size(byte(x))>>\nend\n",
                          ":Shop.all", "Shop.byte"),
                      use("and the part itself", "shop.ex",
                          kElixir + "def all(x), do: <<(x - size(x))::8>>\nend\n", ":Shop.all",
                          "Shop.size")));

INSTANTIATE_TEST_SUITE_P(
    AreAPath, TwoColons,
    ::testing::Values(
        use("in C++", "shop.cpp",
            "namespace shop { int open(); }\nint open();\nint all() { return shop::open(); }\n",
            ":all", "shop::open"),
        use("which is no other's", "shop.cpp",
            "namespace shop { int open(); }\nint open();\nint all() { return shop::open(); }\n",
            ":all", "open", "none"),
        use("in Rust, of an escaped name", "src/lib.rs",
            "mod r#in { pub fn open() {} }\nfn all() { r#in::open(); }\n", ":all", "r#in::open"),
        use("from the top of the crate", "src/lib.rs",
            "mod r#in { pub fn open() {} }\nfn all() { crate::r#in::open(); }\n", ":all",
            "r#in::open"),
        use("of a type", "src/lib.rs",
            "struct r#type;\nimpl r#type { fn open() {} }\nfn all() { r#type::open(); }\n", ":all",
            "r#type::open"),
        use("which a variable is not", "src/lib.rs",
            "struct Till;\nimpl Till { fn open(&self) {} }\n"
            "fn all(r#type: Till) { r#type.open(); }\n",
            ":all", "Till::open"),
        use("in Ruby", "shop.rb",
            "module Shop\n  class Till\n  end\nend\ndef all\n  Shop::Till.new\nend\n", ":all",
            "Shop::Till")));

} // namespace
