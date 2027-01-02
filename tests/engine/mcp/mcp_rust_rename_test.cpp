// What only Rust has to say of a rename: a literal that is given to a macro is no more to the
// grammar than its words, and `mod title;` is the file title.rs.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <utility>

namespace ulsp::test {
namespace {

class EngineMcpRustRename : public McpFixture {
protected:
    std::string rename(const std::string& handle, const std::string& to) {
        return call("rename",
                    R"({"handle":")" + handle + R"(","new_name":")" + to + R"(","apply":true})")
            .text;
    }

    /// A crate with `mod title;` in it, whose file is at `path`.
    void with_title(const std::string& path) {
        spit(repo() / "Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n");
        spit(repo() / "src/lib.rs", "pub mod title;\n\npub fn go() -> u32 {\n"
                                    "    title::text() + crate::title::text()\n}\n");
        spit(repo() / path, kText);
    }

    bool there(const std::string& path) const { return fs::exists(repo() / path); }

    const std::string kText = "pub fn text() -> u32 {\n    1\n}\n";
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

TEST_F(EngineMcpRustRename, TheFileOfAModuleGoesAlong) {
    with_title("src/title.rs");
    start();
    const auto r = rename("src/lib.rs:title", "heading");
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
    EXPECT_NE(r.find("rename from src/title.rs\nrename to src/heading.rs\n"), std::string::npos)
        << r;
    EXPECT_NE(r.find("; its file goes along: src/heading.rs\n"), std::string::npos) << r;
    EXPECT_FALSE(there("src/title.rs"));
    ASSERT_TRUE(there("src/heading.rs"));
    EXPECT_EQ(slurp(repo() / "src/heading.rs"), kText);
    EXPECT_EQ(slurp(repo() / "src/lib.rs"), "pub mod heading;\n\npub fn go() -> u32 {\n"
                                            "    heading::text() + crate::heading::text()\n}\n");
}

// The escape is of the code and not of what it names.
TEST_F(EngineMcpRustRename, TheFileOfAModuleWithAnEscapedNameHasNone) {
    with_title("src/title.rs");
    start();
    const auto r = rename("src/lib.rs:title", "r#type");
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
    EXPECT_FALSE(there("src/title.rs"));
    EXPECT_TRUE(there("src/type.rs")) << r;
    EXPECT_EQ(slurp(repo() / "src/lib.rs"), "pub mod r#type;\n\npub fn go() -> u32 {\n"
                                            "    r#type::text() + crate::r#type::text()\n}\n");
}

// `mod r#type;` is type.rs, which goes along with its module.
TEST_F(EngineMcpRustRename, AModuleWithAnEscapedNameIsRenamedWithItsFile) {
    const auto lib = [](const std::string& name) {
        return "pub mod " + name + ";\nuse " + name +
               "::text;\n\npub fn go() -> u32 {\n    text()\n}\n";
    };
    spit(repo() / "Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n");
    spit(repo() / "src/lib.rs", lib("r#type"));
    spit(repo() / "src/type.rs", kText);
    start();
    const auto r = rename("src/lib.rs:r#type", "heading");
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
    EXPECT_EQ(slurp(repo() / "src/lib.rs"), lib("heading")) << r;
    EXPECT_EQ(slurp(repo() / "src/heading.rs"), kText) << r;
    EXPECT_FALSE(there("src/type.rs"));
}

// A path goes through the module, wherever it begins, whatever else is called so beside it.
TEST_F(EngineMcpRustRename, EachPathThroughAModuleIsWritten) {
    with_title("src/title.rs");
    spit(repo() / "src/lib.rs",
         "pub mod title;\npub mod desk;\nuse crate::title as t;\nuse title::{more, text};\n\n"
         "pub fn go() -> u32 {\n"
         "    title::text() + crate::title::text() + self::title::text() + text() + more()\n}\n\n"
         "pub fn local() -> u32 {\n    let title = 3; // title::text() says so\n"
         "    title + title::text() + t::text()\n}\n\n"
         "#[cfg(test)]\nmod tests {\n    use super::*;\n\n    #[test]\n    fn adds() {\n"
         "        assert_eq!(title::text(), 1);\n        let all = vec![title::text()];\n"
         "        assert_eq!(all.len(), 1);\n    }\n}\n");
    spit(repo() / "src/title.rs",
         "pub struct Row {\n    pub n: u32,\n}\n\npub fn text() -> u32 {\n    1\n}\n\n"
         "pub fn more() -> u32 {\n    crate::title::text() + super::title::text()\n}\n");
    spit(repo() / "src/desk.rs", "use crate::title;\nuse super::title::Row;\n\n"
                                 "pub fn far(r: crate::title::Row, s: Row) -> u32 {\n"
                                 "    title::text() + super::title::text() + r.n + s.n\n}\n");
    start();
    const auto r = rename("src/lib.rs:title", "heading");
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
    EXPECT_EQ(
        slurp(repo() / "src/lib.rs"),
        "pub mod heading;\npub mod desk;\nuse crate::heading as t;\nuse heading::{more, text};\n\n"
        "pub fn go() -> u32 {\n"
        "    heading::text() + crate::heading::text() + self::heading::text() + text() + more()\n"
        "}\n\n"
        "pub fn local() -> u32 {\n    let title = 3; // title::text() says so\n"
        "    title + heading::text() + t::text()\n}\n\n"
        "#[cfg(test)]\nmod tests {\n    use super::*;\n\n    #[test]\n    fn adds() {\n"
        "        assert_eq!(heading::text(), 1);\n        let all = vec![heading::text()];\n"
        "        assert_eq!(all.len(), 1);\n    }\n}\n");
    ASSERT_TRUE(there("src/heading.rs"));
    EXPECT_NE(slurp(repo() / "src/heading.rs")
                  .find("    crate::heading::text() + super::heading::text()\n"),
              std::string::npos);
    EXPECT_EQ(slurp(repo() / "src/desk.rs"),
              "use crate::heading;\nuse super::heading::Row;\n\n"
              "pub fn far(r: crate::heading::Row, s: Row) -> u32 {\n"
              "    heading::text() + super::heading::text() + r.n + s.n\n}\n");
}

// What a macro writes is found from where it is called: nobody says here which `title` that is.
TEST_F(EngineMcpRustRename, APathInTheTextOfAMacroIsAsked) {
    with_title("src/title.rs");
    spit(repo() / "src/lib.rs", "pub mod title;\n\nmacro_rules! read {\n"
                                "    () => {\n        title::text()\n    };\n}\n\n"
                                "pub fn go() -> u32 {\n    read!()\n}\n");
    start();
    const auto r = rename("src/lib.rs:title", "heading");
    EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
    EXPECT_NE(r.find("- src/lib.rs:5  title::text()"), std::string::npos) << r;
    EXPECT_TRUE(there("src/title.rs"));
}

// Counter-example: another module of the name, and who goes through that one.
TEST_F(EngineMcpRustRename, APathThroughAnotherModuleIsNot) {
    with_title("src/title.rs");
    const std::string desk = "pub mod title {\n    pub fn text() -> u32 {\n        2\n    }\n}\n\n"
                             "pub fn far() -> u32 {\n"
                             "    title::text() + crate::desk::title::text()\n}\n";
    spit(repo() / "src/lib.rs", "pub mod desk;\npub mod title;\n\npub fn go() -> u32 {\n"
                                "    title::text() + desk::title::text()\n}\n");
    spit(repo() / "src/desk.rs", desk);
    start();
    const auto r = rename("src/lib.rs:title", "heading");
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
    EXPECT_EQ(slurp(repo() / "src/lib.rs"),
              "pub mod desk;\npub mod heading;\n\npub fn go() -> u32 {\n"
              "    heading::text() + desk::title::text()\n}\n");
    EXPECT_EQ(slurp(repo() / "src/desk.rs"), desk);
}

// One that says its own name in the file has edits there too, and what is there by the new name
// stays: then nothing is written.
TEST_F(EngineMcpRustRename, TheFileOfAModuleIsEditedAndNotPutInThePlaceOfAnother) {
    with_title("src/title.rs");
    const std::string own = "pub fn text() -> u32 {\n    1\n}\n\npub fn twice() -> u32 {\n"
                            "    2 * crate::title::text()\n}\n";
    spit(repo() / "src/title.rs", own);
    spit(repo() / "src/taken.rs", "// of nobody\n");
    start();
    const auto refused = rename("src/lib.rs:title", "taken");
    EXPECT_TRUE(refused.starts_with("status: refused\n")) << refused;
    EXPECT_NE(refused.find("src/taken.rs"), std::string::npos) << refused;
    EXPECT_EQ(slurp(repo() / "src/title.rs"), own);
    EXPECT_TRUE(slurp(repo() / "src/lib.rs").starts_with("pub mod title;\n"));

    const auto r = rename("src/lib.rs:title", "heading");
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
    ASSERT_TRUE(there("src/heading.rs"));
    EXPECT_NE(slurp(repo() / "src/heading.rs").find("2 * crate::heading::text()"),
              std::string::npos);
}

struct Together {
    std::string test;
    std::string path;   // of the module's file
    std::string beside; // a file more
    std::string text;   // of that
};

std::ostream& operator<<(std::ostream& out, const Together& c) {
    return out << c.test;
}

class EngineMcpRustFiles : public EngineMcpRustRename,
                           public testing::WithParamInterface<Together> {};

// Its folder would have to go too, or another `mod` with it: written without that nothing compiles.
TEST_P(EngineMcpRustFiles, OfAModuleThatDoesNotGoAloneRefuseIt) {
    const auto& c = GetParam();
    with_title(c.path);
    spit(repo() / c.beside, c.text);
    start();
    const auto before = slurp(repo() / "src/lib.rs");
    const auto r = rename("src/lib.rs:title", "heading");
    EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
    EXPECT_NE(r.find("more than one file has to be renamed with it"), std::string::npos) << r;
    EXPECT_NE(r.find("its file is found by its name: rename " + c.path), std::string::npos) << r;
    EXPECT_EQ(slurp(repo() / "src/lib.rs"), before);
    EXPECT_EQ(slurp(repo() / c.beside), c.text);
    EXPECT_TRUE(there(c.path));
}

INSTANTIATE_TEST_SUITE_P(
    Rust, EngineMcpRustFiles,
    testing::Values(
        Together{"InItsFolder", "src/title/mod.rs", "src/other.rs", "pub fn far() {}\n"},
        Together{"WithAFolder", "src/title.rs", "src/title/row.rs", "pub fn row() {}\n"},
        Together{"WithAModuleThatIsNotIndexed", "src/title.rs", "src/title.rs",
                 "mod row;\n\npub fn text() -> u32 {\n    1\n}\n"},
        Together{"OfTwo", "src/title.rs", "src/main.rs",
                 "mod title;\n\nfn main() {\n    title::text();\n}\n"},
        Together{"ByItsPath", "src/title.rs", "src/main.rs",
                 "#[path = \"title.rs\"]\nmod other;\n\nfn main() {\n    other::text();\n}\n"}),
    [](const auto& each) { return each.param.test; });

// The line of the definition in `keep` says that whoever asks does the rest.
TEST_F(EngineMcpRustRename, AModuleWhoseFileDoesNotGoAloneIsWrittenWhereKeepSaysSo) {
    with_title("src/title/mod.rs");
    start();
    const auto r = call("rename", R"({"handle":"src/lib.rs:title","new_name":"heading",)"
                                  R"("apply":true,"keep":["src/lib.rs:1"]})")
                       .text;
    EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
    EXPECT_NE(r.find("its file is found by its name: rename src/title/mod.rs"), std::string::npos)
        << r;
    EXPECT_TRUE(slurp(repo() / "src/lib.rs").starts_with("pub mod heading;\n"));
    EXPECT_TRUE(there("src/title/mod.rs"));
}

// A file that a build writes, or one that is too large, is there and in no index.
TEST_F(EngineMcpRustRename, AModuleWhoseFileIsNotKnownIsRefused) {
    with_title("src/title.rs");
    fs::remove(repo() / "src/title.rs");
    start();
    const auto r = rename("src/lib.rs:title", "heading");
    EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
    EXPECT_NE(r.find("its file has to be renamed with it, and none here is known to be it"),
              std::string::npos)
        << r;
    EXPECT_TRUE(slurp(repo() / "src/lib.rs").starts_with("pub mod title;\n"));
}

// Counter-examples: a module that says which file it is, and one that has its items in braces.
TEST_F(EngineMcpRustRename, AModuleThatIsNotFoundByItsNameLeavesTheFile) {
    spit(repo() / "Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n");
    spit(repo() / "src/lib.rs", "#[path = \"title.rs\"]\npub mod title;\n\n"
                                "pub mod inner {\n    pub fn deep() {}\n}\n");
    spit(repo() / "src/title.rs", kText);
    start();
    for (const auto& [handle, to] :
         {std::pair{"src/lib.rs:title", "heading"}, std::pair{"src/lib.rs:inner", "outer"}}) {
        const auto r = rename(handle, to);
        EXPECT_TRUE(r.starts_with("status: applied\n")) << r;
        EXPECT_EQ(r.find("its file"), std::string::npos) << r;
        EXPECT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    }
    EXPECT_TRUE(there("src/title.rs"));
}

} // namespace
} // namespace ulsp::test
