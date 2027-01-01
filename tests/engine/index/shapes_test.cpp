// A class that says of no interface that it has it, and is given where one is wanted: TypeScript
// and a Protocol of Python go by what a type has. Who calls the interface's method may run the
// class's.
#include "name_uses_fixture.hpp"

#include <string>
#include <vector>

namespace ulsp::test {
namespace {

struct Shape {
    std::string what;
    std::string wanted; // the file of the type that is asked for
    std::string given;  // the file of the class
    std::string symbol;
};

class ShapesTest : public NameUses {
protected:
    indexer::NameUses uses(const Shape& each) {
        const std::string end = each.wanted.find("def ") == std::string::npos ? ".ts" : ".py";
        load({{"package.json", "{}"}, {"wanted" + end, each.wanted}, {"given" + end, each.given}});
        return scan(each.symbol);
    }
};

const std::string kWalk = "export function walk(door: Door) { return door.swing(); }\n";
const std::string kProtocol =
    "from typing import Protocol\n\n\nclass Door(Protocol):\n"
    "    def swing(self) -> int: ...\n    def shut(self) -> None: ...\n\n\n"
    "def walk(door: Door) -> int:\n    return door.swing()\n";

TEST_F(ShapesTest, WhoCallsATypeMayRunWhateverHasItsMembers) {
    const std::vector<Shape> shapes{
        {"an interface", "export interface Door { swing(): number }\n" + kWalk,
         "class Barn { swing() { return 2; } lock() {} }\n", "Barn.swing"},
        {"a type", "export type Door = { swing(): number };\n" + kWalk,
         "class Barn { swing() { return 2; } }\n", "Barn.swing"},
        {"a class", "export class Door { swing() { return 1; } }\n" + kWalk,
         "class Barn { swing() { return 2; } }\n", "Barn.swing"},
        {"a member that need not be there",
         "export interface Door { swing(): number; shut?(): void; width?: number }\n" + kWalk,
         "class Barn { swing() { return 2; } }\n", "Barn.swing"},
        {"a member that need not be there, behind blanks",
         "export interface Door { swing(): number; shut ?(): void; width /* cm */ ?: number;\n"
         "  lock // or not\n  ?(): void }\n" +
             kWalk,
         "class Barn { swing() { return 2; } }\n", "Barn.swing"},
        {"what a base has", "export interface Door { swing(): number; shut(): void }\n" + kWalk,
         "class House { shut() {} }\nclass Barn extends House { swing() { return 2; } }\n",
         "Barn.swing"},
        {"what a base that is not here may have",
         "export interface Door { swing(): number; shut(): void }\n" + kWalk,
         "import { House } from 'houses';\n"
         "class Barn extends House { swing() { return 2; } }\n",
         "Barn.swing"},
        {"a field",
         "export interface Door { width: number }\n"
         "export function walk(door: Door) { return door.width; }\n",
         "class Barn { width = 2; }\n", "Barn.width"},
        {"a protocol", kProtocol,
         "class Barn:\n    def swing(self) -> int:\n        return 2\n\n"
         "    def shut(self) -> None:\n        pass\n",
         "Barn.swing"},
        {"a protocol by the name of its module",
         "import typing\n\n\nclass Door(typing.Protocol):\n    def swing(self) -> int: ...\n\n\n"
         "def walk(door: Door) -> int:\n    return door.swing()\n",
         "class Barn:\n    def swing(self) -> int:\n        return 2\n", "Barn.swing"},
        {"a protocol of a type",
         "from typing import Protocol\n\n\nclass Door(Protocol[T]):\n"
         "    def swing(self) -> int: ...\n\n\n"
         "def walk(door: Door) -> int:\n    return door.swing()\n",
         "class Barn:\n    def swing(self) -> int:\n        return 2\n", "Barn.swing"}};
    for (const Shape& each : shapes) {
        const auto found = uses(each);
        EXPECT_EQ(found.through, 1U) << each.what;
        EXPECT_FALSE(found.none()) << each.what;
    }
}

TEST_F(ShapesTest, AnotherShapeIsNotGivenThere) {
    const std::vector<Shape> shapes{
        {"a member short", "export interface Door { swing(): number; shut(): void }\n" + kWalk,
         "class Barn { swing() { return 2; } }\n", "Barn.swing"},
        {"a class with a private member",
         "export class Door { private hinge = 1; swing() { return this.hinge; } }\n" + kWalk,
         "class Barn { hinge = 1; swing() { return 2; } }\n", "Barn.swing"},
        {"nobody calls it", "export interface Door { swing(): number }\n",
         "class Barn { swing() { return 2; } }\n", "Barn.swing"},
        {"an interface, which is no object", "export interface Door { swing(): number }\n" + kWalk,
         "interface Barn { swing(): number }\n", "Barn.swing"},
        {"a class of Python that is no protocol",
         "class Door:\n    def swing(self) -> int:\n        return 1\n\n\n"
         "def walk(door: Door) -> int:\n    return door.swing()\n",
         "class Barn:\n    def swing(self) -> int:\n        return 2\n", "Barn.swing"}};
    for (const Shape& each : shapes) {
        const auto found = uses(each);
        EXPECT_EQ(found.through, 0U) << each.what;
        EXPECT_TRUE(found.none()) << each.what;
    }
}

// What is declared is told once.
TEST_F(ShapesTest, ADeclaredInterfaceIsNoOtherOne) {
    const auto found = uses({"declared", "export interface Door { swing(): number }\n" + kWalk,
                             "import { Door } from './wanted';\n"
                             "class Barn implements Door { swing() { return 2; } }\n",
                             "Barn.swing"});
    EXPECT_EQ(found.overridden.size(), 1U);
    EXPECT_EQ(found.through, 1U);
}

} // namespace
} // namespace ulsp::test
