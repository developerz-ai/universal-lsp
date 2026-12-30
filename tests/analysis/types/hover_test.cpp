// A function hovered at its name is spelled the way its language declares one
// (`func (Repo) Find(string) Store`, `Store find(String)`, `fn find(str) ->
// Store`); every other type, and a language without such a form, as a type.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

struct Hover {
    std::string language;
    std::string text;
    std::string needle;
    std::string expected;
};

std::string hover(const Hover& h) {
    const auto in = test::infer_text(h.language, h.text);
    const auto at = h.text.find(h.needle);
    if (at == std::string::npos) {
        return "<needle not in the text>";
    }
    const auto found = in.types->at(static_cast<std::uint32_t>(at), h.text);
    return found ? found->type : "<none>";
}

class HoverStyle : public ::testing::TestWithParam<Hover> {};

TEST_P(HoverStyle, SpellsAFunctionAsItsDeclaration) {
    EXPECT_EQ(hover(GetParam()), GetParam().expected) << GetParam().text;
}

INSTANTIATE_TEST_SUITE_P(
    Languages, HoverStyle,
    ::testing::Values(
        Hover{"go",
              "package p\ntype Store struct{}\ntype Repo struct{ s Store }\n"
              "func (r *Repo) Find(k string) Store { return r.s }\n"
              "func use(r *Repo) { r.Find(\"a\") }\n",
              "Find(\"a\")", "func (Repo) Find(string) Store"},
        Hover{"go",
              "package p\ntype Store struct{}\nfunc Open(p string) Store { return Store{} }\n",
              "Open", "func Open(string) Store"},
        Hover{"java",
              "class Store {}\nclass Repo { Store s; Store find(String k) { return s; } }\n",
              "find", "Store find(String)"},
        Hover{"rust",
              "struct Store {}\nstruct Repo { s: Store }\n"
              "impl Repo { fn find(&self, k: &str) -> Store { Store {} } }\n",
              "find", "fn find(str) -> Store"},
        Hover{"swift",
              "class Store {}\nclass Repo { func find(id: String) -> Store { Store() } }\n", "find",
              "func find(String) -> Store"},
        Hover{"kotlin", "class Store\nclass Repo { fun find(id: String): Store = Store() }\n",
              "find", "fun find(String): Store"},
        Hover{"csharp",
              "class Store {}\nclass Repo { Store Find(string id) { return new Store(); } }\n",
              "Find", "Store Find(string)"},
        Hover{"c", "struct store { int hits; };\nstruct store *open(int n) { return 0; }\n", "open",
              "store open(int)"},
        // Not a function: spelled as a type.
        Hover{"java", "class Store {}\nclass Repo { Store s; }\n", "s;", "Store"},
        // A language without a declaration form: the type.
        Hover{"typescript",
              "class Store {}\nfunction find(id: string): Store { return new Store(); }\n", "find",
              "(string) => Store"},
        // A type written in place: all that it says, of what makes an object too.
        Hover{"typescript", "class Row {}\ndeclare const make: { new (): Row; label: string };\n",
              "make:", "{ label: string; new (): Row }"},
        Hover{"typescript",
              "class Row {}\ndeclare const make: { new (id: string): Row; label: string };\n",
              "make:", "{ label: string; new (…): Row }"}),
    [](const auto& param_info) {
        return param_info.param.language + std::to_string(param_info.index);
    });

} // namespace
