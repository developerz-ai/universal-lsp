// What only Rust has to say of a rename: a literal that is given to a macro is no more to the
// grammar than its words, and `mod title;` is the file title.rs.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace ulsp::test {
namespace {

class EngineMcpRustRename : public McpFixture {
protected:
    std::string rename(const std::string& handle, const std::string& to) {
        return call("rename",
                    R"({"handle":")" + handle + R"(","new_name":")" + to + R"(","apply":true})")
            .text;
    }
};

// `Sq { w }` gives the field `w` what the variable has, which keeps its name.
TEST_F(EngineMcpRustRename, AFieldThatAMacroIsGivenKeepsItsValue) {
    spit(repo() / "Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n");
    spit(repo() / "src/lib.rs", "pub struct Sq {\n    pub w: u32,\n    pub h: u32,\n}\n\n"
                                "pub fn all(w: u32, h: u32) -> Vec<Sq> {\n"
                                "    vec![Sq { w, h }, Sq { h, w }, Sq { h, w: w }]\n}\n\n"
                                "pub fn one(w: u32, h: u32) -> Sq {\n    Sq { w, h }\n}\n");
    start();
    const auto r = rename("Sq.w", "width");
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
    const auto text = slurp(repo() / "src/lib.rs");
    EXPECT_NE(text.find("vec![Sq { width: w, h }, Sq { h, width: w }, Sq { h, width: w }]\n"),
              std::string::npos)
        << text;
    EXPECT_NE(text.find("    Sq { width: w, h }\n"), std::string::npos) << text;
}

// The other side: the function is another, and the field keeps its name.
TEST_F(EngineMcpRustRename, AFunctionThatAMacroIsGivenLeavesTheFieldItsName) {
    spit(repo() / "Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n");
    spit(repo() / "src/parts.rs", "pub fn make() -> u32 {\n    1\n}\n");
    spit(repo() / "src/lib.rs", "mod parts;\nuse parts::make;\n\n"
                                "pub struct Kit {\n    pub make: fn() -> u32,\n}\n\n"
                                "pub fn all() -> Vec<Kit> {\n    vec![Kit { make }]\n}\n");
    start();
    const auto r = rename("src/parts.rs:make", "build");
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
    const auto text = slurp(repo() / "src/lib.rs");
    EXPECT_NE(text.find("vec![Kit { make: build }]\n"), std::string::npos) << text;
    EXPECT_NE(text.find("    pub make: fn() -> u32,\n"), std::string::npos) << text;
}

} // namespace
} // namespace ulsp::test
