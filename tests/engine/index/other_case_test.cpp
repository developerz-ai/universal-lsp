// PHP takes `OPEN()` for `open()`: a use that spells the name in another case is one, and a search
// by the name does not find it. Whoever writes is asked about it.
#include "name_uses_fixture.hpp"

#include <set>
#include <string>

namespace ulsp::test {
namespace {

using Places = std::set<std::string>;

class OtherCase : public NameUses {
protected:
    void SetUp() override {
        NameUses::SetUp();
        load({{"shop.php", "<?php\nnamespace Shop;\n"
                           "function area($x) { return $x; }\n"            // 3
                           "class Till {\n"                                // 4
                           "    const OPEN = 1;\n"                         // 5
                           "    public function open() { return 1; }\n"    // 6
                           "    public function two() {\n"                 // 7
                           "        return $this->OPEN() + self::OPEN;\n"  // 8
                           "    }\n"                                       // 9
                           "    public static function make() {\n"         // 10
                           "        return new till;\n"                    // 11
                           "    }\n}\n"                                    // 13
                           "class Low extends Till {\n"                    // 14
                           "    public function Open() { return 3; }\n}\n" // 15
                           "class Door {\n"                                // 17
                           "    public function OPEN() { return 2; }\n"    // 18
                           "    public function two() {\n"                 // 19
                           "        return $this->Open();\n    }\n}\n"},   // 20
              {"use.php", "<?php\nuse Shop\\Till;\nuse function Shop\\AREA;\n"
                          "function go(TILL $t, \\Shop\\TILL $u, $x) {\n" // 4
                          "    AREA(1);\n"                                // 5
                          "    \\Shop\\Area(2);\n"                        // 6
                          "    $t->Open();\n"                             // 7
                          "    $x->oPen();\n"                             // 8
                          "    TILL::make();\n"                           // 9
                          "    $TILL = 'TILL';\n"                         // 10
                          "    // TILL, AREA, OPEN\n"                     // 11
                          "    return $x->TILL . $x->OPEN . AREA;\n}\n"}, // 12
              {"other.php", "<?php\nnamespace Bank;\nuse Shop\\Till as TILL;\n"
                            "function area() {}\nAREA();\n$a = new TILL();\n"
                            "$b = new \\Bank\\TILL();\n"},
              {"same.php", "<?php\nnamespace Shop;\nArea(3);\n$k = new TILL;\n"}});
    }
};

TEST_F(OtherCase, OfAMethodIsAsked) {
    EXPECT_EQ(unexplained("Shop\\Till::open"),
              (Places{"shop.php:8", "shop.php:15", "use.php:7", "use.php:8"}));
}

// `$x` may be anything: a method that is called exactly so is meant before one that is not.
TEST_F(OtherCase, OfAMethodIsNotAskedWhereAnotherHasTheVeryName) {
    load({{"shop.php", "<?php\nclass Till {\n    public function open() { return 1; }\n}\n"
                       "class Door {\n    public function OPEN() { return 2; }\n}\n"},
          {"use.php", "<?php\nfunction go($x, Till $t) {\n    $x->OPEN();\n    $x->Open();\n"
                      "    $t->OPEN();\n}\n"}});
    EXPECT_EQ(unexplained("Till::open"), (Places{"use.php:4", "use.php:5"}));
}

TEST_F(OtherCase, OfAClassIsAsked) {
    EXPECT_EQ(unexplained("Shop\\Till"),
              (Places{"shop.php:11", "use.php:4", "use.php:9", "same.php:4"}));
}

TEST_F(OtherCase, OfAFunctionIsAsked) {
    EXPECT_EQ(unexplained("Shop\\area"),
              (Places{"use.php:3", "use.php:5", "use.php:6", "same.php:3"}));
}

// Only who writes is: an answer about its uses is not held up by the pass over the files.
TEST_F(OtherCase, IsNotLookedForByAQuestion) {
    const indexer::NameScan scan{.root = repo(), .limit = 50};
    EXPECT_TRUE(indexer::unexplained_uses(*snap_, node("Shop\\area"), scan).unexplained.empty());
}

// A language in which the two are two names.
TEST_F(OtherCase, OfAnotherLanguageIsAnotherName) {
    load({{"a.py", "class Till:\n    def open(self):\n        return 1\n\n\ndef go(x):\n"
                   "    return x.OPEN()\n"}});
    EXPECT_EQ(unexplained("Till.open"), Places{});
}

} // namespace
} // namespace ulsp::test
