// A rename of a type writes the heads of the blocks that add to it, `impl Till {}` or `extension
// Till {}`, and one of a trait those that give it to a type, whatever else stands in the block.
#include "marked_rename.hpp"

namespace ulsp::test {
namespace {

const std::vector<MarkedRename>& cases() {
    static const std::vector<MarkedRename> kCases{
        {"RustTypes",
         {{"src/lib.rs", R"(pub mod desk;
pub mod far;
pub struct <!Till!><T> { pub sum: T }
pub trait Shop {}
impl <<Till>><u8> {
    pub fn open(&self) -> u8 { self.sum }
}
impl<T> <<Till>><T> {}
impl<T> Shop for <<Till>><T> {}
impl<'a, T> Shop for &'a <<Till>><T> {}
impl desk::Till {}
mod low {
    struct Till;
    impl Till {}
    impl super::<<Till>><u16> {}
}
)"},
          {"src/desk.rs", "pub struct Till;\nimpl Till {\n    fn open(&self) {}\n}\n"},
          {"src/far.rs", "use crate::<<Till>>;\nimpl <<Till>><u32> {\n    fn far(&self) {}\n}\n"
                         "impl crate::Shop for u32 {}\n"}}},
        // Nothing in the block writes the name.
        {"RustBareImpl",
         {{"src/lib.rs", "pub struct <!Till!> { pub sum: usize }\nimpl <<Till>> {\n"
                         "    pub fn open(&self) -> usize { self.sum }\n}\n"}}},
        {"RustPath",
         {{"src/lib.rs", "pub mod desk;\nimpl desk::<<Till>> {\n    fn open(&self) {}\n}\n"},
          {"src/desk.rs", "pub struct <!Till!>;\n"}}},
        {"RustTraits",
         {{"src/lib.rs", R"(pub mod far;
pub struct Low;
pub trait <!Till!> {}
impl <<Till>> for Low {}
impl <<Till>> for u32 {}
impl <<Till>> for [u8] {}
impl<T: Clone> <<Till>> for Vec<T> {}
mod low {
    use super::*;
    struct Fake;
    impl <<Till>> for Fake {}
    impl <<Till>> for Low {}
}
)"},
          {"src/far.rs", "use crate::{Low, <<Till>>};\nimpl <<Till>> for &Low {}\n"}}},
        {"SwiftTypes",
         {{"Sources/Shop/Till.swift", "class <!Till!> {}\nprotocol Shop {}\n"},
          {"Sources/Shop/Far.swift",
           "extension <<Till>> {\n  func open() {}\n}\nextension <<Till>>: Shop {}\n"}}},
        {"SwiftProtocols",
         {{"Sources/Shop/Till.swift", "class Low {}\nprotocol <!Till!> {}\n"},
          {"Sources/Shop/Far.swift", "extension Low: <<Till>> {}\nextension Int: <<Till>> {}\n"}}},
        {"ElixirModules",
         {{"lib/till.ex", "defmodule <!Till!> do\n  defstruct [:sum]\nend\n"},
          {"lib/shop.ex",
           "defprotocol Shop do\n  def open(x)\nend\n\n"
           "defimpl Shop, for: <<Till>> do\n  def open(x), do: x.sum\nend\n\n"
           "defimpl Shop, for: [Integer, <<Till>>] do\n  def open(x), do: x\nend\n"}}},
        {"ElixirProtocols",
         {{"lib/till.ex", "defprotocol <!Till!> do\n  def open(x)\nend\n"},
          {"lib/shop.ex", "defimpl <<Till>>, for: Integer do\n  def open(x), do: x\nend\n\n"
                          "defmodule Low do\n  defstruct [:sum]\n\n  defimpl <<Till>> do\n"
                          "    def open(x), do: x.sum\n  end\nend\n"}}},
        {"GoReceivers",
         {{"till/till.go", "package till\n\ntype <!Till!> struct{}\n"},
          {"till/far.go", "package till\n\nfunc (t *<<Till>>) Open() {}\n\n"
                          "func (<<Till>>) Shut() {}\n"}}},
        {"HaskellClasses",
         {{"Shop.hs", "module Shop where\n\nclass <!Till!> a where\n  open :: a -> Int\n\n"
                      "instance <<Till>> Int where\n  open x = x\n"}}},
        // No block, and what it is built on has no definition to be the base of.
        {"TypescriptClassWithoutAName",
         {{"src/till.ts", "export class <!Till!> {}\n"},
          {"src/low.ts",
           "import { <<Till>> } from './till';\nexport default class extends <<Till>> {}\n"}}},
    };
    return kCases;
}

class EngineMcpBlockHeads : public MarkedRenames {};

TEST_P(EngineMcpBlockHeads, WritesTheProvenAndAsksOfTheRest) {
    writes_the_proven_and_asks_of_the_rest(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpBlockHeads, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

} // namespace
} // namespace ulsp::test
