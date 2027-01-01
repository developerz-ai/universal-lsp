// PHP: `$user->posts` reads a property. That it runs the method `posts()` is the work of a
// `__get`, and of those Laravel's models and collections alone are known to run what has the name.
#include "edge_cases.hpp"
#include "one_save.hpp"

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PhpMagic : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PhpMagic, RunsAMethodOfTheName) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// `$this->posts` in a class with the method `posts()` that begins with `head`.
EdgeCase reads(const char* what, const std::string& head, const char* expected,
               const std::string& kind = "class Till", const std::string& read = "$this->posts") {
    return {what,
            {{"a.php", "<?php\nnamespace App;\nuse Illuminate\\Database\\Eloquent\\Model;\n"
                       "use Illuminate\\Foundation\\Auth\\User as Known;\nuse Lib\\Far;\n"
                       "use MongoDB\\Laravel\\Eloquent\\Model as Mongo;\n"
                       "use App\\Eloquent\\Model as Ours;\nuse Lib\\Eloquent\\Model as Theirs;\n" +
                           kind + " " + head +
                           "\n  function posts() { return 1; }\n  function run() { return " + read +
                           "; }\n}\n"},
             {"b.php", "<?php\nnamespace App;\nclass Base extends "
                       "\\Illuminate\\Database\\Eloquent\\Model {}\nclass Plain {}\n"
                       "trait Magic { function __get($name) { return null; } }\n"
                       "trait Quiet { function hush() {} }\n"
                       "class Own extends Base { function __get($name) { return null; } }\n"},
             {"c.php", "<?php\nnamespace App\\Eloquent;\nclass Model {}\n"}},
            "a.php:App\\Till::run",
            "a.php:App\\Till::posts",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    AProperty, PhpMagic,
    ::testing::Values(
        reads("of a model", "extends Model {", "certain"),
        reads("of a model by another name", "extends Known {", "certain"),
        reads("of what is built on one here", "extends Base {", "certain"),
        reads("of a class of a library, which may declare it", "extends Far {", "candidate"),
        reads("of a class that has nothing of the kind", "extends Plain {", "candidate"),
        reads("of one whose __get does what it likes", "{ function __get($name) { return $name; }",
              "candidate"),
        reads("of a model with another __get", "extends Model { function __get($n) { return 1; }",
              "candidate"),
        reads("of a model with one from a trait", "extends Model { use Magic;", "candidate"),
        reads("of a model with a trait that has none", "extends Model { use Quiet;", "certain"),
        reads("of what is built on one with another", "extends Own {", "candidate"),
        reads("of a model of another database", "extends Mongo {", "certain"),
        reads("of a class here that is only called so", "extends Ours {", "candidate"),
        reads("of one of a library that is only called so", "extends Theirs {", "candidate"),
        reads("of whoever uses a trait", "{", "candidate", "trait Till"),
        reads("that is called", "extends Plain {", "certain", "class Till", "$this->posts()")));

/// `$this->map` in the class of that name in Laravel, which has `own` beside the method.
EdgeCase collection(const char* what, const std::string& own, const char* expected) {
    return {
        what,
        {{"c.php", "<?php\nnamespace Illuminate\\Support;\n"
                   "use Illuminate\\Support\\Traits\\EnumeratesValues;\n"
                   "class Collection {\n" +
                       own + "\n  function map() {}\n  function run() { return $this->map; }\n}\n"},
         {"t.php", "<?php\nnamespace Illuminate\\Support\\Traits;\ntrait EnumeratesValues {\n"
                   "  function __get($key) { return 1; }\n}\n"}},
        "c.php:Illuminate\\Support\\Collection::run",
        "c.php:Illuminate\\Support\\Collection::map",
        expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfLaravelItself, PhpMagic,
    ::testing::Values(collection("a collection", "  use EnumeratesValues;", "certain"),
                      collection("one that has it itself", "  function __get($key) { return 1; }",
                                 "certain"),
                      collection("a stub of one, which has none", "", "candidate")));

/// `posts()` stands in Base, or in a trait that Till uses, and the object is a Till with `own`.
EdgeCase object(const char* what, const std::string& till, const std::string& of,
                const char* expected, const std::string& own = {}) {
    return {what,
            {{"a.php", "<?php\nnamespace App;\nuse Illuminate\\Database\\Eloquent\\Model;\n"
                       "class Base extends Model { function posts() {} }\n"
                       "trait HasPosts { function posts() {} }\n"
                       "class Till extends " +
                           till + own +
                           " function run() { return $this->posts; } }\n"
                           "function go(Till $till) { return $till->posts; }\n"}},
            of,
            till.starts_with("Base") ? "a.php:App\\Base::posts" : "a.php:App\\HasPosts::posts",
            expected};
}

const std::string kGet = " function __get($name) { return null; }";
const std::string kThis = "a.php:App\\Till::run";
const std::string kGiven = "a.php:App\\go";

INSTANTIATE_TEST_SUITE_P(
    OfTheClassOfTheObject, PhpMagic,
    ::testing::Values(object("a method of the class above", "Base {", kThis, "certain"),
                      object("and of an object that is given", "Base {", kGiven, "certain"),
                      object("whose class has another __get", "Base {", kThis, "candidate", kGet),
                      object("so the one that is given", "Base {", kGiven, "candidate", kGet),
                      object("one of its trait", "Model { use HasPosts;", kThis, "certain"),
                      object("one of its trait, of an object that is given",
                             "Model { use HasPosts;", kGiven, "certain"),
                      object("beside another __get", "Model { use HasPosts;", kGiven, "candidate",
                             kGet)));

// The class above gets a `__get`, of which nothing in a.php says a word.
TEST(PhpMagicSaves, LeaveWhatAFreshGraphSays) {
    const std::string base = "<?php\nnamespace App;\nclass Base extends "
                             "\\Illuminate\\Database\\Eloquent\\Model {";
    const test::Save save{"a __get comes",
                          {{"a.php", "<?php\nnamespace App;\nclass Till extends Base {\n"
                                     "  function posts() {}\n"
                                     "  function run() { return $this->posts; }\n}\n"},
                           {"b.php", base + " }\n"}},
                          {{"b.php", base + kGet + " }\n"}}};
    test::leaves_what_a_fresh_graph_says(save, test::Start::extracted);
    test::leaves_what_a_fresh_graph_says(save, test::Start::restored);
}

} // namespace
