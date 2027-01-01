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

// `$x` may be anything, and which of the two is called so by the letter says nothing of it.
TEST_F(OtherCase, OfAMethodIsAskedWhereAnotherHasTheVeryName) {
    load({{"shop.php", "<?php\nclass Till {\n    public function open() { return 1; }\n}\n"
                       "class Door {\n    public function OPEN() { return 2; }\n}\n"},
          {"use.php", "<?php\nfunction go($x, Till $t) {\n    $x->OPEN();\n    $x->Open();\n"
                      "    $t->OPEN();\n}\nfunction by(Door $d) {\n    $d->OPEN();\n}\n"}});
    EXPECT_EQ(unexplained("Till::open"), (Places{"use.php:3", "use.php:4", "use.php:5"}));
}

// A function is called by its name alone, whatever a method of an object is called.
TEST_F(OtherCase, OfAFunctionIsNotAskedOfAnObject) {
    load({{"a.php", "<?php\nfunction area() { return 1; }\n"
                    "function go($t) {\n    \\AREA();\n    T::AREA();\n"
                    "    return $t->AREA() + $t?->AREA();\n}\n"}});
    EXPECT_EQ(unexplained("a.php:area"), Places{"a.php:4"});
}

// What stands before a name is read as PHP does: by the `use` that gives it, else in the namespace
// around the place, and a file may have several.
TEST_F(OtherCase, IsOfTheNamespaceThatTheCodeSays) {
    load({{"shop.php", "<?php\nnamespace Shop\\Sub;\nclass Till {}\nfunction area() {}\n"},
          {"use.php", "<?php\nuse Shop\\Sub as S;\nuse Shop;\nuse Bank\\Sub;\n"
                      "$a = new S\\TILL;\n"          // 5
                      "$b = new Shop\\Sub\\TILL;\n"  // 6
                      "$c = new Sub\\TILL;\n"        // 7: Bank's
                      "$d = new Other\\Sub\\TILL;\n" // 8
                      "S\\AREA();\n"},               // 9
          {"in.php", "<?php\nnamespace Shop;\n$a = new Sub\\TILL;\n"},
          {"two.php", "<?php\nnamespace Shop\\Sub {\n    AREA();\n}\n"
                      "namespace Bank {\n    function area() {}\n    AREA();\n}\n"}});
    EXPECT_EQ(unexplained("Shop\\Sub\\Till"), (Places{"use.php:5", "use.php:6", "in.php:3"}));
    EXPECT_EQ(unexplained("Shop\\Sub\\area"), (Places{"use.php:9", "two.php:3"}));
}

// `namespace\AREA()` is of the namespace around it, whatever the file imports.
TEST_F(OtherCase, IsOfItsOwnNamespaceWhereTheCodeSaysSo) {
    load({{"shop.php", "<?php\nnamespace Shop;\nclass Till {}\nfunction area() {}\n"},
          {"in.php", "<?php\nnamespace Shop;\nuse function Bank\\AREA;\n"
                     "namespace\\AREA();\n"           // 4
                     "$a = new NAMESPACE\\TILL();\n"  // 5
                     "$b = namespace\\Sub\\AREA();\n" // 6
                     "// namespace\\AREA()\n"         // 7
                     "$c = 'namespace\\TILL';\n"},    // 8
          {"other.php", "<?php\nnamespace Bank;\nnamespace\\AREA();\nnew namespace\\TILL();\n"}});
    EXPECT_EQ(unexplained("Shop\\area"), Places{"in.php:4"});
    EXPECT_EQ(unexplained("Shop\\Till"), Places{"in.php:5"});
}

// What a name is of its syntax says, whatever stands between the two words.
TEST_F(OtherCase, IsAClassWhereItIsMadeOrAnAttribute) {
    load({{"shop.php", "<?php\nnamespace Shop;\nclass Till {}\nfunction area() {}\n"},
          {"in.php", "<?php\nnamespace Shop;\n"
                     "$a = new /* one */ namespace\\TILL();\n"   // 3
                     "#[namespace\\TILL(1)]\nfunction by() {}\n" // 4
                     "$b = namespace\\AREA /* it */ ();\n"}});   // 6
    EXPECT_EQ(unexplained("Shop\\Till"), (Places{"in.php:3", "in.php:4"}));
    EXPECT_EQ(unexplained("Shop\\area"), Places{"in.php:6"});
}

// A file may have several namespaces, and each imports for itself.
TEST_F(OtherCase, IsWhatItsOwnNamespaceImports) {
    load({{"shop.php", "<?php\nnamespace Shop\\Sub;\nclass Till {}\n"},
          {"use.php", "<?php\nnamespace X {\n    use Bank\\Till;\n    use Bank as S;\n"
                      "    new TILL();\n}\nnamespace Y {\n    use Shop\\Sub\\Till;\n"
                      "    use Shop\\Sub as S;\n    new TILL();\n    new S\\TILL();\n}\n"},
          {"flat.php", "<?php\nnamespace X;\nuse Bank\\Till;\nnew TILL();\nnamespace Y;\n"
                       "use Shop\\Sub\\Till;\nnew TILL();\n"}});
    EXPECT_EQ(unexplained("Shop\\Sub\\Till"), (Places{"use.php:10", "use.php:11", "flat.php:7"}));
}

// `use const` takes no function, and a namespace with a function of its own calls that one.
TEST_F(OtherCase, IsNoConstantAndNotTheOneOfAnotherNamespace) {
    load({{"shop.php", "<?php\nnamespace Shop;\nfunction area() {}\nconst AREA = 1;\n"},
          {"all.php", "<?php\nfunction area() {}\n"},
          {"use.php", "<?php\nuse const Shop\\AREA;\nuse function Shop\\Area;\necho AREA;\n"},
          {"in.php", "<?php\nnamespace Shop;\nAREA();\n"},
          {"far.php", "<?php\nnamespace Far;\nAREA();\n"}});
    EXPECT_EQ(unexplained("Shop\\area"), (Places{"in.php:3", "use.php:3"}));
    EXPECT_EQ(unexplained("all.php:area"), Places{"far.php:3"});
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
