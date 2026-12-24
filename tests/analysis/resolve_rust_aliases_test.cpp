// `type K = Kind;` then `K::new()`, `K::One`: the alias names a type of the workspace, and a
// path goes on there (Lookup::rust_unaliased). One that leads out of it, or round, ends.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class RustAliases : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(RustAliases, LeadToTheirType) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase rust(const char* what, const std::string& code, const std::string& to,
              const std::string& expected) {
    return {
        what,
        {{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
         {"src/lib.rs", "pub mod kinds;\n" + code},
         {"src/kinds.rs",
          "pub enum Kind { One, Two }\n"
          "impl Kind { pub fn new() -> Self { Kind::One } pub fn go(&self) {} }\n"
          "pub struct Other;\nimpl Other { pub fn new() -> Self { Other } pub fn go(&self) {} }\n"
          "pub type Far = Kind;\n"}},
        "src/lib.rs:run",
        "src/kinds.rs:" + to,
        expected};
}

INSTANTIATE_TEST_SUITE_P(
    Rust, RustAliases,
    ::testing::Values(
        rust("a function of the type", "use kinds::Kind;\ntype K = Kind;\nfn run() { K::new(); }\n",
             "Kind::new", "certain"),
        rust("its variant", "use kinds::Kind;\ntype K = Kind;\nfn run() -> Kind { K::Two }\n",
             "Kind::Two", "certain"),
        rust("named by a path", "type K = kinds::Kind;\nfn run() { K::new(); }\n", "Kind::new",
             "certain"),
        rust("of another module", "fn run() { kinds::Far::new(); }\n", "Kind::new", "certain"),
        rust("an alias of an alias", "type K = kinds::Far;\nfn run() { K::new(); }\n", "Kind::new",
             "certain"),
        rust("a value of it", "use kinds::Kind;\ntype K = Kind;\nfn run(k: K) { k.go(); }\n",
             "Kind::go", "certain"),
        rust("not another type's function",
             "use kinds::Kind;\ntype K = Kind;\nfn run() { K::new(); }\n", "Other::new", "none"),
        rust("out of the workspace", "type R<T> = Result<T, String>;\nfn run() { R::new(); }\n",
             "Kind::new", "none"),
        rust("in a circle", "type A = B;\ntype B = A::B;\nfn run() { A::new(); }\n", "Kind::new",
             "none"),
        rust("a reference to one", "type P = &'static kinds::Kind;\nfn run() { P::new(); }\n",
             "Kind::new", "none")));

} // namespace
