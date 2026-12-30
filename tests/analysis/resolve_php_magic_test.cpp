// PHP: `$user->posts` reads a property. That it runs the method `posts()` is the work of a
// `__get`, and of those Laravel's models and collections alone are known to run what has the name.
#include "edge_cases.hpp"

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
                       "use Illuminate\\Foundation\\Auth\\User as Known;\nuse Lib\\Far;\n" +
                           kind + " " + head +
                           "\n  function posts() { return 1; }\n  function run() { return " + read +
                           "; }\n}\n"},
             {"b.php", "<?php\nnamespace App;\nclass Base extends "
                       "\\Illuminate\\Database\\Eloquent\\Model {}\nclass Plain {}\n"}},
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
        reads("of whoever uses a trait", "{", "candidate", "trait Till"),
        reads("that is called", "extends Plain {", "certain", "class Till", "$this->posts()"),
        EdgeCase{"of a collection",
                 {{"c.php", "<?php\nnamespace Illuminate\\Support;\nclass Collection {\n"
                            "  function map() {}\n  function run() { return $this->map; }\n}\n"}},
                 "c.php:Illuminate\\Support\\Collection::run",
                 "c.php:Illuminate\\Support\\Collection::map",
                 "certain"}));

} // namespace
