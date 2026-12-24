// The name of a type where another definition has it: its constructors, its destructor, the
// members that stand outside it. None is a use of the type, and a rename of the type alone
// leaves each of them wrong (Java: "invalid method declaration", C++: another class's).
#include "engine/index/callers.hpp"
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <ostream>

namespace ulsp::test {
namespace {

struct TypeName {
    std::string test;
    std::string path;
    std::string type;
    std::string text; // `|` before each place that is renamed with the type
};

std::ostream& operator<<(std::ostream& out, const TypeName& c) {
    return out << c.test;
}

const std::vector<TypeName>& type_names() {
    static const std::vector<TypeName> kCases{
        {"Java", "till/Till.java", "Till",
         "class Till {\n  |Till() { this(1); }\n  |Till(int n) {}\n"
         "  static Till of() { return new Till(2); }\n}\n"},
        {"JavaRecord", "till/Pair.java", "Pair",
         "record Pair(int x) {\n  |Pair {\n    assert x > 0;\n  }\n}\n"},
        {"JavaNested", "till/Shop.java", "Shop",
         "class Shop {\n  |Shop() {}\n  static class Till {\n    Till(Shop shop) {}\n  }\n}\n"},
        {"Csharp", "till/Till.cs", "Till",
         "class Till {\n  static |Till() {}\n  public |Till(int n) {}\n  ~|Till() {}\n"
         "  static Till Of() { return new Till(2); }\n}\n"},
        {"Dart", "till/till.dart", "Till",
         "class Till {\n  final int n;\n  |Till(this.n);\n  |Till.empty() : n = 0;\n"
         "  factory |Till.of(int n) => |Till(n);\n  const |Till._(this.n);\n}\n"},
        {"Cpp", "till/till.cpp", "Till",
         "class Till {\npublic:\n  explicit |Till(int n);\n  |Till(const Till& other) = default;\n"
         "  virtual ~|Till();\n  int count() const;\n  struct Key { Key(); };\n};\n"
         "|Till::|Till(int n) {}\n|Till::~|Till() {}\nint |Till::count() const { return 1; }\n"
         "|Till::Key::Key() {}\nint main() {\n  Till t(3);\n  return t.count();\n}\n"},
        {"CppNested", "till/key.cpp", "Key",
         "struct Till {\n  struct Key {\n    |Key();\n    int k() const;\n  };\n};\n"
         "Till::|Key::|Key() {}\nint Till::|Key::k() const { return 1; }\n"},
        {"CppNamespace", "till/ns.cpp", "Till",
         "namespace shop {\nstruct Till {\n  |Till();\n  ~|Till();\n};\n}\n"
         "shop::|Till::|Till() {}\nshop::|Till::~|Till() {}\n"},
        {"CppTemplate", "till/box.cpp", "Till",
         "template <class T>\nclass Till {\npublic:\n  |Till(T v);\n  ~|Till();\n};\n"
         "template <class T>\n|Till<T>::|Till(T v) {}\ntemplate <class T>\n"
         "|Till<T>::~|Till() {}\n"},
        // What is called another name in the language is no name of the type's.
        {"Kotlin", "till/till.kt", "Till",
         "class Till(val n: Int) {\n  constructor() : this(1)\n}\nfun make(): Till = Till(2)\n"},
        {"Python", "till/till.py", "Till",
         "class Till:\n    def __init__(self):\n        pass\n\n\ndef make():\n    return "
         "Till()\n"},
    };
    return kCases;
}

class TypeNames : public NameUses, public testing::WithParamInterface<TypeName> {
protected:
    std::uint32_t type(const std::string& name) const {
        const auto rows = indexer::resolve_symbol(*snap_, name);
        const auto found = std::ranges::find_if(rows, [&](const auto row) {
            return analysis::graph::names_type(snap_->symbols().kind[row]);
        });
        EXPECT_NE(found, rows.end()) << name;
        return found == rows.end() ? 0 : snap_->row_node(*found);
    }

    static std::set<std::uint32_t> places(const std::vector<indexer::NameUse>& uses) {
        std::set<std::uint32_t> out;
        for (const auto& use : uses) {
            out.insert(use.begin);
        }
        return out;
    }
};

TEST_P(TypeNames, WhatIsRenamedWithTheTypeIsTold) {
    std::string text = GetParam().text;
    std::set<std::uint32_t> expected;
    for (auto at = text.find('|'); at != std::string::npos; at = text.find('|', at)) {
        text.erase(at, 1);
        expected.insert(static_cast<std::uint32_t>(at));
    }
    load({{GetParam().path, text}});
    const auto uses =
        indexer::unexplained_uses(*snap_, type(GetParam().type), {.root = repo(), .limit = 50});
    EXPECT_EQ(places(uses.along), expected);
    for (const auto& use : uses.unexplained) {
        ADD_FAILURE() << "unexplained: " << at(use.file, use.line) << "  " << use.code;
    }
}

// A constructor is not renamed alone: who asks for it asks for its type.
TEST_P(TypeNames, AConstructorCalledWhatItsTypeIsAnswersForTheType) {
    std::string text = GetParam().text;
    const bool named_so = text.find('|') != std::string::npos;
    std::erase(text, '|');
    load({{GetParam().path, text}});
    const auto& t = snap_->symbols();
    const auto owner = snap_->graph().ref(type(GetParam().type)).row;
    std::size_t constructors = 0;
    for (const auto row : snap_->rows_of_file(snap_->file_index(GetParam().path).value())) {
        const bool answers = indexer::name_owner(*snap_, row) == owner;
        const bool spells = t.name(row) == GetParam().type || t.name(row) == "~" + GetParam().type;
        EXPECT_EQ(answers, spells) << t.qualified_name(row);
        constructors += answers && row != owner ? 1U : 0U;
    }
    EXPECT_EQ(constructors != 0, named_so);
}

INSTANTIATE_TEST_SUITE_P(Languages, TypeNames, testing::ValuesIn(type_names()),
                         [](const auto& test) { return test.param.test; });

// Two programs of one repository each have a `Till`: a destructor is its own file's.
TEST_F(NameUses, TheDestructorOfAnotherProgramsClassIsNotOurs) {
    const std::string text = "struct Till {\n  ~Till();\n};\nTill::~Till() {}\n";
    load({{"a/main.cpp", text}, {"b/main.cpp", text}});
    std::set<std::string> along;
    for (const auto& use : scan("a/main.cpp:Till").along) {
        along.insert(at(use.file, use.line));
    }
    EXPECT_EQ(along, (std::set<std::string>{"a/main.cpp:2", "a/main.cpp:4"}));
}

// A case of the template has the template's name: neither is renamed without the other, and
// no edge says that they are one.
TEST_F(NameUses, ASpecializationsConstructorIsNotProven) {
    load({{"till.cpp", "template <class T>\nstruct Till {\n  Till();\n};\n"
                       "template <>\nstruct Till<int> {\n  Till();\n};\n"}});
    const auto uses = scan("till.cpp:Till");
    std::set<std::string> open;
    for (const auto& use : uses.unexplained) {
        open.insert(at(use.file, use.line));
    }
    EXPECT_EQ(open, (std::set<std::string>{"till.cpp:6", "till.cpp:7"}));
}

} // namespace
} // namespace ulsp::test
