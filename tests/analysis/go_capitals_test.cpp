// What Go hands out of a package begins with a capital, one of any script: no other package saw
// `Éclair`.
#include "support.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

extract::Visibility seen(const std::string& name) {
    const auto facts = test::extract("go", "package p\nfunc " + name + "() {}\n");
    return facts.defs.visibility[test::find_def(facts, name)];
}

TEST(GoCapitals, OfAnyScriptHandANameOut) {
    for (const std::string name : {"Load", "Éclair", "Ωmega", "Жук", "\xF0\x90\x90\x80pen"}) {
        EXPECT_EQ(seen(name), extract::Visibility::public_) << name;
    }
}

TEST(GoCapitals, NothingElseDoes) {
    // `ǅ` is a capital and a small letter in one, which Go takes for no capital.
    for (const std::string name : {"load", "éclair", "_Load", "ωmega", "жук", "中", "ǅata"}) {
        EXPECT_EQ(seen(name), extract::Visibility::private_) << name;
    }
}

} // namespace
