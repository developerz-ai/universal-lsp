#include "cpp_targets.hpp"

#include <gtest/gtest.h>

namespace ulsp::analysis {
namespace {

TEST(CppVisits, DataMemberPointerTypeAssociatesOwnerNamespace) {
    const auto actual = test::targets_in(
        "namespace app { struct X { int member; }; template<class T> void inspect(T) {} }\n"
        "template<class T> struct Box {};\n"
        "void run(Box<int app::X::*> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1"), 1);
}

TEST(CppVisits, DataMemberPointerValueDoesNotAssociateOwnerNamespace) {
    const auto actual = test::targets_in(
        "namespace app { struct X { int member; }; template<class T> void inspect(T) {} }\n"
        "template<auto V> struct Box {};\n"
        "void inspect(...);\nvoid run(Box<&app::X::member> x) { inspect(x); }\n");
    EXPECT_EQ(std::ranges::count(actual, "main.cpp:1") + std::ranges::count(actual, "? main.cpp:1"),
              0);
}
} // namespace
} // namespace ulsp::analysis
