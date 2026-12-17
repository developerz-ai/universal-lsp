// Which extension a call means is decided as Kotlin decides it: by scope, the
// nearest first, and by dispatch, the most derived override first; where
// the file cannot tell, unknown.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

std::string at(const std::string& text, std::string_view needle) {
    return test::type_at(test::infer_text("kotlin", text), text, needle);
}

const std::string kTypes = "class Repo\nopen class Cache\nclass Store : Cache()\n";

TEST(TypesExtensions, AnOverrideInTheClassCalledFromWins) {
    const std::string text =
        kTypes + "open class Base {\n  open fun Repo.find(): Cache = Cache()\n"
                 "  fun inBase(r: Repo) { val b = r.find() }\n}\n"
                 "class Derived : Base() {\n  override fun Repo.find(): Store = Store()\n"
                 "  fun inDerived(r: Repo) { val d = r.find() }\n}\n";
    EXPECT_EQ(at(text, "d ="), "Store");
    EXPECT_EQ(at(text, "b ="), "<none>") << "`this` may be a Derived: dispatch decides";
}

TEST(TypesExtensions, ALocalExtensionHidesATopLevelOne) {
    const std::string text = kTypes + "fun Repo.find(): Cache = Cache()\n"
                                      "fun f(r: Repo) {\n  fun Repo.find(): Store = Store()\n"
                                      "  val x = r.find()\n}\n"
                                      "fun g(r: Repo) { val y = r.find() }\n";
    EXPECT_NE(at(text, "x ="), "Cache");
    EXPECT_EQ(at(text, "y ="), "Cache") << "outside the function, the top-level one";
}

} // namespace
