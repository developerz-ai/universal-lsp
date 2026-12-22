// Invalidation, checked whole: random edits to every language's resolve
// fixture, and the updated graph compared with a fresh one after each. The
// same seeds give the same edits, so a failure here repeats; the message names
// the edit and the first answers that differ.
#include "random_saves.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace ulsp::analysis;
namespace fs = std::filesystem;

class RandomSaves : public testing::TestWithParam<std::tuple<std::string, std::uint32_t>> {};

TEST_P(RandomSaves, LeaveWhatAFreshGraphSays) {
    const auto& [language, seed] = GetParam();
    const auto project = test::read_tree(fs::path(ULSP_ANALYSIS_FIXTURES) / language / "resolve");
    test::RandomSaves saves(project, seed);
    ASSERT_TRUE(saves.any()) << language << " has no source file";
    int resolved_nothing = 0;
    for (int edit = 0; edit < 60; ++edit) {
        const auto before = saves.files_resolved();
        const auto wrong = saves.step();
        ASSERT_EQ(wrong, "") << "seed " << seed << ", edit " << edit;
        resolved_nothing += saves.only_shifted() && saves.files_resolved() == before ? 1 : 0;
    }
    // A shifted file resolves nothing, or the test no longer covers that path.
    // An edit that changed no text, or an import, does not show it.
    EXPECT_GT(resolved_nothing, 0);
}

// A `.h` goes from C to C++ and back as its text does, its names and the
// edges to them with it, whoever includes it. One ctest entry per seed: all
// twelve in one were 8 s of CPU, at the per-test budget under load.
class RandomSavesOfHeaders : public testing::TestWithParam<std::uint32_t> {};

TEST_P(RandomSavesOfHeaders, ChangeLanguageAndLeaveWhatAFreshGraphSays) {
    const test::Project project{
        {"include/shape.h", "struct shape { int sides; };\nint area(struct shape *s);\n"
                            "int scale(int n);\n"},
        {"include/box.h", "#include \"shape.h\"\nnamespace box {\nclass Box {\npublic:\n"
                          "  int area() const;\n  int grow(int by) { return scale(by); }\n};\n}\n"},
        {"src/shape.c", "#include \"../include/shape.h\"\nint scale(int n) { return n; }\n"
                        "int area(struct shape *s) { return scale(s->sides); }\n"},
        {"src/box.cpp", "#include \"../include/box.h\"\nnamespace box {\n"
                        "int Box::area() const { return scale(2); }\n}\n"
                        "int use() { box::Box b; return b.grow(1) + b.area(); }\n"}};
    const std::uint32_t seed = GetParam();
    test::RandomSaves saves(project, seed);
    for (int edit = 0; edit < 60; ++edit) {
        ASSERT_EQ(saves.step(), "") << "seed " << seed << ", edit " << edit;
    }
}

INSTANTIATE_TEST_SUITE_P(Seeds, RandomSavesOfHeaders, testing::Range(1U, 13U));

// Imports of one block, one inline module and one class, names that get another one
// on the way, globs both ways: what a file depends on reaches through all of them.
const test::Project kScopedRust{
    {"src/lib.rs", "pub mod a;\npub mod b;\nmod face;\nuse crate::face::{run, Thing};\n"
                   "fn one() { use crate::b::f; f(); run(); }\nfn two() { f(); Thing::new(); }\n"
                   "mod tests {\n    use super::*;\n    fn t() { two(); run(); a::f(); }\n}\n"},
    {"src/a.rs", "pub fn f() {}\npub fn g() {}\npub mod inner {\n    pub fn f() {}\n}\n"
                 "pub use crate::b::*;\n"},
    {"src/b.rs", "pub fn f() {}\npub struct Thing;\nimpl Thing { pub fn new() {} }\n"
                 "pub use crate::a::g as h;\npub use crate::a::*;\n"},
    {"src/face.rs", "pub use crate::a::{f as run, inner::f};\npub use crate::b::{Thing, h};\n"
                    "use args::f as other;\nmod args;\nfn go() { other(); h(); }\n"},
    {"src/face/args.rs", "use super::h;\npub fn f() { h(); super::go(); }\n"}};
const test::Project kScopedPython{
    {"a.py", "def f(): ...\nclass T:\n    def go(self): ...\n"},
    {"b.py", "from a import f as g\nfrom a import T\ndef f(): ...\ndef make() -> T: ...\n"},
    {"u.py", "from a import f\ndef one():\n    from b import f, g\n    f()\n    g()\n"
             "def two():\n    from b import make\n    make().go()\n    f()\n"
             "class C:\n    from b import f\n    def m(self):\n        f()\n"}};
const test::Project kScopedPhp{
    {"composer.json", "{\"autoload\": {\"psr-4\": {\"App\\\\\": \"src/\"}}}"},
    {"lib/text.php", "<?php\nnamespace App;\nfunction format() {}\nfunction area() {}\n"},
    {"src/Shape.php", "<?php\nnamespace App;\nclass Shape { public function go() {} }\n"
                      "function area(): Shape { return new Shape(); }\n"},
    {"index.php", "<?php\nnamespace Web;\nuse function App\\format as fmt;\n"
                  "use function App\\{area, gone as away};\nuse App\\Shape;\n"
                  "function go() { fmt(); area()->go(); away(); }\nfunction fmt2() { go(); }\n"}};

/// Seeds `first` on, `seeds` of them, sixty saves each: a few seconds of work, one test.
void saves_leave_a_fresh_graph(const test::Project& project, std::uint32_t first,
                               std::uint32_t seeds = 6) {
    for (std::uint32_t seed = first; seed < first + seeds; ++seed) {
        test::RandomSaves saves(project, seed);
        for (int edit = 0; edit < 60; ++edit) {
            ASSERT_EQ(saves.step(), "") << "seed " << seed << ", edit " << edit;
        }
    }
}

TEST(RandomSavesOfScopedImports, RustFirstSeeds) {
    saves_leave_a_fresh_graph(kScopedRust, 1);
}

TEST(RandomSavesOfScopedImports, RustLaterSeeds) {
    saves_leave_a_fresh_graph(kScopedRust, 7);
}

TEST(RandomSavesOfScopedImports, PythonFirstSeeds) {
    saves_leave_a_fresh_graph(kScopedPython, 1);
}

TEST(RandomSavesOfScopedImports, PythonLaterSeeds) {
    saves_leave_a_fresh_graph(kScopedPython, 7);
}

TEST(RandomSavesOfScopedImports, PhpFirstSeeds) {
    saves_leave_a_fresh_graph(kScopedPhp, 1);
}

TEST(RandomSavesOfScopedImports, PhpLaterSeeds) {
    saves_leave_a_fresh_graph(kScopedPhp, 7);
}

// Routes and what serves them, each way an edge out of one is made: a name, a
// closure, a decorated function, an action named by convention, and prefixes
// from elsewhere in the file. Each save rebuilds a fresh graph to compare: four
// seeds a test keeps each under the per-test budget.
const test::Project kRoutes{
    {"config/routes.rb", "Rails.application.routes.draw do\n  get 'about', to: 'pages#about'\n"
                         "  namespace :api do\n    resources :users, only: [:show]\n  end\nend\n"},
    {"app/pages_controller.rb", "class PagesController\n  def about\n    load_page\n  end\n"
                                "  def load_page\n  end\nend\n"},
    {"app/api/users_controller.rb",
     "module Api\n  class UsersController\n    def show\n    end\n  end\nend\n"},
    {"web/api.py", "from web.store import load\nrouter = APIRouter(prefix='/shop')\n\n\n"
                   "@router.get('/{id}')\ndef show(id):\n    return load(id)\n\n\n"
                   "def other():\n    pass\n"},
    {"web/store.py", "def load(id):\n    return id\n"},
    {"src/app.ts", "import { show } from './users';\nimport { auth } from './auth';\n"
                   "const router = express.Router();\nrouter.get('/:id', auth, show);\n"
                   "app.use('/users', router);\napp.post('/in', () => { show(); });\n"},
    {"src/users.ts", "export function show() {}\nexport function list() {}\n"},
    {"src/auth.ts", "export function auth() {}\n"}};

TEST(RandomSavesOfRoutes, FirstSeedsLeaveWhatAFreshGraphSays) {
    saves_leave_a_fresh_graph(kRoutes, 1, 4);
}

TEST(RandomSavesOfRoutes, LaterSeedsLeaveWhatAFreshGraphSays) {
    saves_leave_a_fresh_graph(kRoutes, 5, 4);
}

std::vector<std::string> languages() {
    std::vector<std::string> out;
    for (const auto& entry : fs::directory_iterator(ULSP_ANALYSIS_FIXTURES)) {
        if (fs::is_directory(entry.path() / "resolve")) {
            out.push_back(entry.path().filename().string());
        }
    }
    std::ranges::sort(out);
    return out;
}

INSTANTIATE_TEST_SUITE_P(Languages, RandomSaves,
                         testing::Combine(testing::ValuesIn(languages()),
                                          testing::Values(1U, 2U, 3U, 4U)),
                         [](const auto& param) {
                             return std::get<0>(param.param) + "_seed" +
                                    std::to_string(std::get<1>(param.param));
                         });

} // namespace
