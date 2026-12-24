// Who may name a member of a C++ class, whatever macros stand between the members.
#include "support.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

/// The simple name of each field and method, and `+` public, `#` protected, `-` private,
/// `?` for what is not known.
std::map<std::string, char> access(std::string_view source) {
    const auto facts = test::extract("cpp", source);
    std::map<std::string, char> out;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (!is_member(facts, d)) {
            continue;
        }
        using enum extract::Visibility;
        const auto says = facts.defs.visibility[d];
        out[std::string(facts.str(facts.defs.name[d]))] = says == public_      ? '+'
                                                          : says == protected_ ? '#'
                                                          : says == private_   ? '-'
                                                                               : '?';
    }
    return out;
}

using Access = std::map<std::string, char>;

TEST(CppAccess, AMemberIsWhatTheSpecifierAboveItSays) {
    EXPECT_EQ(access("class A {\n  int a;\npublic:\n  int b;\nprotected:\n  int c;\n};\n"),
              (Access{{"a", '-'}, {"b", '+'}, {"c", '#'}}));
    EXPECT_EQ(access("struct A {\n  int a;\n#if X\nprivate:\n#endif\n  int b;\n};\n"),
              (Access{{"a", '+'}, {"b", '-'}}));
}

TEST(CppAccess, ANestedClassSaysNothingOfTheOneAroundIt) {
    EXPECT_EQ(access("class A {\npublic:\n  struct B : private C {\n    int b;\n"
                     "  private:\n    int p;\n  };\n  int a;\n};\n"),
              (Access{{"a", '+'}, {"b", '+'}, {"p", '-'}}));
}

// Q_OBJECT stood where a type does, and `public:` was a field of that type: all of a Qt
// class was private.
TEST(CppAccess, TheMacrosOfAQtClassHideNoSection) {
    const std::string rest = "public:\n  void show();\nsignals:\n  void changed(int value);\n"
                             "public slots:\n  void refresh();\nprivate:\n  int size;\n"
                             "Q_SIGNALS:\n  void moved();\nprivate Q_SLOTS:\n  void slot();\n};\n";
    const Access want{{"show", '+'}, {"changed", '+'}, {"refresh", '+'},
                      {"size", '-'}, {"moved", '+'},   {"slot", '-'}};
    for (const std::string macros :
         {"Q_OBJECT\n", "Q_OBJECT\n\n", "Q_OBJECT\n  Q_PROPERTY(int size READ size)\n",
          "Q_OBJECT\n  Q_DISABLE_COPY(Widget)\n", "Q_GADGET\n"}) {
        auto found = access("class Widget : public QObject {\n  " + macros + rest);
        // The grammar takes a macro that is called for a method, and so does the index.
        std::erase_if(found, [](const auto& member) { return member.first.starts_with("Q_"); });
        EXPECT_EQ(found, want) << macros;
    }
}

TEST(CppAccess, AFieldOrALabelOfTheWordIsNoSection) {
    EXPECT_EQ(access("class A {\n  int signals : 3;\n  int a;\n"
                     "  void f() {\n  signals:\n    return;\n  }\n  int b;\n};\n"),
              (Access{{"signals", '-'}, {"a", '-'}, {"f", '-'}, {"b", '-'}}));
}

} // namespace
