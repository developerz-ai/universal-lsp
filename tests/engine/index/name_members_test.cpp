// Members and constants used in a way that no reference of the index records: taken out of
// an object by a pattern, named by a label, read in a format string. Each was "none found",
// and a rename left it behind.
#include "name_uses_fixture.hpp"

#include <set>
#include <string>

namespace ulsp::test {
namespace {

using Lines = std::set<std::string>;

class NameMembers : public NameUses {};

TEST_F(NameMembers, RustFormatStrings) {
    load({{"Cargo.toml", "[package]\nname = \"shop\"\n"},
          {"src/lib.rs", "pub const LIMIT: usize = 3;\n"
                         "pub fn show() { println!(\"{LIMIT}\"); }\n"
                         "pub fn wide(x: u32) -> String { format!(\"{x:>LIMIT$}\") }\n"
                         "pub fn debug() { println!(\"{LIMIT:?}\"); }\n"
                         // None of these reads the constant.
                         "pub fn braces() { println!(\"{{LIMIT}} LIMIT\"); }\n"
                         "pub fn text() -> &'static str { \"{LIMIT} \" }\n"
                         "pub fn total() -> u32 { 1 }\n"
                         "pub fn local(total: u32) { println!(\"{total}\"); }\n"
                         "#[error(\"{code} of a till\")]\npub struct Shut { code: u32 }\n"}});
    EXPECT_EQ(told("LIMIT"), (Lines{"src/lib.rs:2", "src/lib.rs:3", "src/lib.rs:4"}));
    EXPECT_EQ(told("total"), Lines{});
    EXPECT_EQ(told("Shut.code"), (Lines{"src/lib.rs:9"}));
}

} // namespace
} // namespace ulsp::test
