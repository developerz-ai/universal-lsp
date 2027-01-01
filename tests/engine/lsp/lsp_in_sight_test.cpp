// A class with a method `veer` beside others that have one, in a text that no index has: a file
// that was never saved, one in no folder, a method that was typed since. `other.veer()` in it is
// the other's, or nobody's to say; to stand in the class proves nothing for it.
// lsp_same_name_test.cpp asks the same of files that are indexed.
#include "lsp_unsaved_fixture.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class LspInSight : public LspBuffers {
protected:
    void SetUp() override {
        show({{"bay/two.ts", "export class Two {\n  veer() { return 1; }\n}\n"},
              {"bay/dock.ts", "export function dock() { return 1; }\n"},
              {"bay/typed.ts", "import { Two } from './two';\nexport class Quay {\n"
                               "  turn(other: Two) { return other.veer(); }\n"
                               "  blind(other: any) { return 0; }\n}\n"},
              {"bay/hull.ts", "export class Hull {\n  heave() { return 1; }\n}\n"},
              {"bay/sloop.ts", "import { Hull } from './hull';\nexport class Sloop extends Hull {\n"
                               "  run() { return this.heave(); }\n}\n"},
              {"bay/Boat.java", "package bay;\nclass Boat {\n  int veer() { return 1; }\n}\n"},
              {"bay/boat.hpp", "#pragma once\nstruct Boat {\n  int veer() { return 1; }\n};\n"},
              {"bay/two.py", "class Two:\n    def veer(self):\n        return 1\n"}});
    }

    /// The places of `veer` in the file, by which of them they are.
    Places places(const std::string& path, const std::vector<int>& which) const {
        Places out;
        for (const int nth : which) {
            out.push_back(spot(path, "veer", nth));
        }
        return out;
    }

    /// The callers of the method that is the first `veer` of the file, by where they are defined.
    std::vector<Loc> callers(const std::string& path) {
        const auto [file, line, character] = spot(path, "veer");
        return hierarchy_ends("incomingCalls", file, line, character);
    }

    std::string hover(const Loc& from) {
        const auto& [path, line, character] = from;
        return dump(request("textDocument/hover", at(uri(path), line, character)));
    }

    static constexpr const char* guessed = "not proven";
};

// Each receiver has a type that the text says: a parameter, a field, what a function gives.
constexpr const char* kKnown = "import { Two } from './two';\nexport class Quay {\n"
                               "  box: Two = new Two();\n"
                               "  veer() { return 0; }\n"
                               "  turn(other: Two) { return other.veer(); }\n"
                               "  deep() { return this.box.veer(); }\n"
                               "  made() { return make().veer(); }\n"
                               "  own() { return this.veer(); }\n"
                               "}\nfunction make(): Two { return new Two(); }\n";

TEST_F(LspInSight, OfAnotherTypeIsThatTypes) {
    create("bay/new.ts", kKnown);
    EXPECT_EQ(renamed(spot("bay/new.ts", "veer")), places("bay/new.ts", {0, 4}))
        << refusal(spot("bay/new.ts", "veer"));
    auto theirs = places("bay/new.ts", {1, 2, 3});
    theirs.push_back(spot("bay/two.ts", "veer"));
    theirs.push_back(spot("bay/typed.ts", "veer")); // on the disk
    EXPECT_EQ(renamed(spot("bay/two.ts", "veer")), theirs) << refusal(spot("bay/two.ts", "veer"));
    EXPECT_EQ(callers("bay/new.ts"), (Places{spot("bay/new.ts", "own")}));
    for (const auto& from : places("bay/new.ts", {1, 2, 3})) {
        const auto& [path, line, character] = from;
        EXPECT_EQ(definition(path, line, character), (Places{spot("bay/two.ts", "veer")}));
    }
}

TEST_F(LspInSight, OfAnotherTypeIsThatTypesInJava) {
    create("bay/Quay.java", "package bay;\nclass Quay {\n  int veer() { return 0; }\n"
                            "  int turn(Boat other) { return other.veer(); }\n"
                            "  int own() { return veer() + this.veer(); }\n}\n");
    EXPECT_EQ(renamed(spot("bay/Quay.java", "veer")), places("bay/Quay.java", {0, 2, 3}))
        << refusal(spot("bay/Quay.java", "veer"));
    EXPECT_EQ(renamed(spot("bay/Boat.java", "veer")),
              (Places{spot("bay/Boat.java", "veer"), spot("bay/Quay.java", "veer", 1)}))
        << refusal(spot("bay/Boat.java", "veer"));
    EXPECT_EQ(callers("bay/Quay.java"), (Places{spot("bay/Quay.java", "own")}));
}

TEST_F(LspInSight, OfAnotherTypeIsThatTypesBehindAnArrow) {
    create("bay/quay.cpp", "#include \"boat.hpp\"\nstruct Quay {\n  int veer() { return 0; }\n"
                           "  int turn(Boat* other) { return other->veer(); }\n"
                           "  int own() { return veer() + this->veer(); }\n};\n");
    EXPECT_EQ(renamed(spot("bay/quay.cpp", "veer")), places("bay/quay.cpp", {0, 2, 3}))
        << refusal(spot("bay/quay.cpp", "veer"));
    EXPECT_EQ(renamed(spot("bay/boat.hpp", "veer")),
              (Places{spot("bay/boat.hpp", "veer"), spot("bay/quay.cpp", "veer", 1)}))
        << refusal(spot("bay/boat.hpp", "veer"));
    EXPECT_EQ(callers("bay/quay.cpp"), (Places{spot("bay/quay.cpp", "own")}));
}

// The names of a class of Python are there for its body, and for no function in it: a lambda is
// one.
TEST_F(LspInSight, OfAClassBodyALambdaSeesNothing) {
    create("bay/new.py", "def veer():\n    return 1\n\n\nclass Quay:\n    def veer(self):\n"
                         "        return 2\n\n    straight = veer\n"
                         "    late = lambda self: veer()\n");
    const auto to = [&](int nth) {
        const auto [path, line, character] = spot("bay/new.py", "veer", nth);
        return definition(path, line, character);
    };
    EXPECT_EQ(to(2), places("bay/new.py", {1}));
    EXPECT_EQ(to(3), places("bay/new.py", {0}));
    EXPECT_EQ(renamed(spot("bay/new.py", "veer")), places("bay/new.py", {0, 3}))
        << refusal(spot("bay/new.py", "veer"));
    EXPECT_EQ(renamed(spot("bay/new.py", "veer", 1)), places("bay/new.py", {1, 2}))
        << refusal(spot("bay/new.py", "veer", 1));
}

TEST_F(LspInSight, OfAnotherTypeIsNotTheOneInSightOfPython) {
    create("bay/new.py", "from bay.two import Two\n\n\nclass Quay:\n    def veer(self):\n"
                         "        return 0\n\n    def turn(self, other: Two):\n"
                         "        return other.veer()\n\n    def own(self):\n"
                         "        return self.veer()\n");
    EXPECT_EQ(renamed(spot("bay/new.py", "veer")), places("bay/new.py", {0, 2}))
        << refusal(spot("bay/new.py", "veer"));
    EXPECT_EQ(renamed(spot("bay/two.py", "veer")),
              (Places{spot("bay/new.py", "veer", 1), spot("bay/two.py", "veer")}))
        << refusal(spot("bay/two.py", "veer"));
}

// `self` is what the parameter of the name says: of a static method no object stands in front.
TEST_F(LspInSight, OfASelfThatIsDeclaredIsItsTypesInPython) {
    create("bay/new.py", "from bay.two import Two\n\n\nclass Quay:\n    def veer(self):\n"
                         "        return 0\n\n    @staticmethod\n    def turn(self: Two):\n"
                         "        return self.veer()\n\n    def own(self):\n"
                         "        return self.veer()\n");
    const auto to = [&](int nth) {
        const auto [path, line, character] = spot("bay/new.py", "veer", nth);
        return definition(path, line, character);
    };
    EXPECT_EQ(to(1), places("bay/two.py", {0}));
    EXPECT_EQ(to(2), places("bay/new.py", {0}));
    EXPECT_EQ(renamed(spot("bay/new.py", "veer")), places("bay/new.py", {0, 2}))
        << refusal(spot("bay/new.py", "veer"));
    // `self: T` is of the class still, whatever `T` stands for.
    create("bay/more.py", "from typing import TypeVar\n\nT = TypeVar(\"T\")\n\n\nclass Buoy:\n"
                          "    def heel(self):\n        return 0\n\n    def turn(self: T) -> T:\n"
                          "        self.heel()\n        return self\n");
    const auto [path, line, character] = spot("bay/more.py", "heel", 1);
    EXPECT_EQ(definition(path, line, character), (Places{spot("bay/more.py", "heel")}));
}

// Nobody knows what `other` is: no answer calls it proven, and no rename goes past it in silence.
TEST_F(LspInSight, OfAnUnknownTypeIsAGuess) {
    create("bay/new.ts", "export class Quay {\n  veer() { return 0; }\n"
                         "  turn(other: any) { return other.veer(); }\n"
                         "  own() { return this.veer(); }\n}\n");
    for (const auto& from : {spot("bay/new.ts", "veer"), spot("bay/two.ts", "veer")}) {
        const auto why = refusal(from);
        EXPECT_NE(why.find("bay/new.ts:3"), std::string::npos) << why;
    }
    EXPECT_NE(refusal(spot("bay/new.ts", "veer", 1)), "");
    EXPECT_NE(hover(spot("bay/new.ts", "veer", 1)).find(guessed), std::string::npos);
    EXPECT_EQ(hover(spot("bay/new.ts", "veer", 2)).find(guessed), std::string::npos);
    EXPECT_EQ(callers("bay/new.ts"), (Places{spot("bay/new.ts", "own")}));
}

TEST_F(LspInSight, OfAnUnknownTypeIsAGuessInAFileOfNoFolder) {
    const std::string path = "../apart.ts";
    create(path, "export class Quay {\n  veer() { return 0; }\n"
                 "  turn(other: any) { return other.veer(); }\n"
                 "  own() { return this.veer(); }\n}\n");
    EXPECT_NE(hover(spot(path, "veer", 1)).find(guessed), std::string::npos);
    EXPECT_EQ(hover(spot(path, "veer", 2)).find(guessed), std::string::npos);
}

// The method is typed, in a file that is indexed without it.
TEST_F(LspInSight, OfAnotherTypeIsThatTypesBesideAMethodThatWasTyped) {
    edit("bay/typed.ts", "return 0; }",
         "return other.box; }\n  veer() { return 0; }\n  own() { return this.veer(); }\n"
         "  late(some: Two) { return some.veer(); }");
    const auto own = places("bay/typed.ts", {1, 2});
    EXPECT_EQ(renamed(spot("bay/typed.ts", "veer", 1)), own)
        << refusal(spot("bay/typed.ts", "veer", 1));
    EXPECT_EQ(renamed(spot("bay/two.ts", "veer")),
              (Places{spot("bay/two.ts", "veer"), spot("bay/typed.ts", "veer"),
                      spot("bay/typed.ts", "veer", 3)}))
        << refusal(spot("bay/two.ts", "veer"));
    edit("bay/typed.ts", "other.box", "other.veer()");
    const auto why = refusal(spot("bay/typed.ts", "veer", 2)); // the method, by now
    EXPECT_NE(why.find("bay/typed.ts:4"), std::string::npos) << why;
}

// The class had the method of its base until this one was typed.
TEST_F(LspInSight, OfTheObjectIsTheNearestMethodThatWasTyped) {
    const auto call = spot("bay/sloop.ts", "heave");
    const auto [path, line, character] = call;
    EXPECT_EQ(definition(path, line, character), (Places{spot("bay/hull.ts", "heave")}));
    edit("bay/sloop.ts", "this.heave(); }\n", "this.heave(); }\n  heave() { return 2; }\n");
    EXPECT_EQ(definition(path, line, character), (Places{spot("bay/sloop.ts", "heave", 1)}));
    for (const auto& from : all_of("heave")) {
        EXPECT_EQ(renamed(from), std::optional(all_of("heave"))) << refusal(from);
    }
}

// What the text says is of the class: its name, a value that it makes, a scope that has a name.
TEST_F(LspInSight, OfItsOwnTypeIsProven) {
    create("bay/new.ts", "export class Quay {\n  static veer() { return 0; }\n"
                         "  static one() { return Quay.veer(); }\n"
                         "  static two() { return this.veer(); }\n}\n");
    EXPECT_EQ(renamed(spot("bay/new.ts", "veer")), places("bay/new.ts", {0, 1, 2}))
        << refusal(spot("bay/new.ts", "veer"));
    create("bay/more.ts", "export class Buoy {\n  heel() { return 0; }\n"
                          "  one(other: Buoy) { return other.heel(); }\n"
                          "  two() { const buoy = new Buoy(); return buoy.heel(); }\n}\n");
    EXPECT_EQ(renamed(spot("bay/more.ts", "heel")), std::optional(all_of("heel")))
        << refusal(spot("bay/more.ts", "heel"));
    create("bay/kit.js", "const kit = {};\nkit.reef = () => 1;\n"
                         "kit.go = () => kit.reef();\n");
    EXPECT_EQ(hover(spot("bay/kit.js", "reef", 1)).find(guessed), std::string::npos);
}

// A class has none of the methods of its objects: what is asked of it is the base's `static` one,
// or nobody's.
TEST_F(LspInSight, OfTheClassIsNoMethodOfItsObjects) {
    create("bay/new.ts", "export class Base {\n  static veer() { return 1; }\n}\n"
                         "export class Late extends Base {\n  veer() { return 2; }\n}\n"
                         "export const go = () => Late.veer();\n");
    const auto [path, line, character] = spot("bay/new.ts", "veer", 2);
    EXPECT_EQ(definition(path, line, character), places("bay/new.ts", {0}));
    create("bay/more.ts", "export class Buoy {\n  heel() { return 0; }\n}\n"
                          "export const go = () => Buoy.heel();\n"
                          "export enum Tide { Low }\nexport const at = Tide.Low;\n");
    const auto [file, row, column] = spot("bay/more.ts", "heel", 1);
    EXPECT_EQ(definition(file, row, column), Places{});
    const auto why = refusal(spot("bay/more.ts", "heel"));
    EXPECT_NE(why.find("bay/more.ts:4"), std::string::npos) << why;
    // What an enum has is the type's, though no `static` says so.
    for (const auto& from : all_of("Low")) {
        EXPECT_EQ(renamed(from), std::optional(all_of("Low"))) << refusal(from);
    }
}

// The method of the class is no `dock()`: that is what the import brings.
TEST_F(LspInSight, ANameThatStandsAloneIsNoMethodOfAScript) {
    create("bay/new.ts", "import { dock } from './dock';\nexport class Till {\n"
                         "  dock() { return 2; }\n  run() { return dock(); }\n"
                         "  own() { return this.dock(); }\n}\n");
    const auto alone = spot("bay/new.ts", "dock", 3);
    const auto& [path, line, character] = alone;
    EXPECT_EQ(definition(path, line, character), (Places{spot("bay/dock.ts", "dock")}));
    EXPECT_EQ(renamed(spot("bay/dock.ts", "dock")),
              (Places{spot("bay/dock.ts", "dock"), spot("bay/new.ts", "dock"), alone}))
        << refusal(spot("bay/dock.ts", "dock"));
    EXPECT_EQ(renamed(spot("bay/new.ts", "dock", 2)),
              (Places{spot("bay/new.ts", "dock", 2), spot("bay/new.ts", "dock", 4)}))
        << refusal(spot("bay/new.ts", "dock", 2));
}

TEST_F(LspInSight, OfTheBaseIsNotTheOneBesideIt) {
    create("bay/new.ts", "import { Two } from './two';\nexport class Late extends Two {\n"
                         "  veer() { return super.veer() + 1; }\n}\n");
    const auto [path, line, character] = spot("bay/new.ts", "veer", 1);
    EXPECT_EQ(definition(path, line, character), (Places{spot("bay/two.ts", "veer")}));
}

} // namespace
} // namespace ulsp::test
