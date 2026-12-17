// Which extension a call means is decided as Kotlin decides it: by scope, the
// nearest first, and by dispatch, the most derived override first; where
// the file cannot tell, unknown.
#include "solver_support.hpp"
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

// A local extension of the receiver's class hides one of a class above it,
// as it hides one of the class itself.
TEST(TypesExtensions, ALocalExtensionHidesOneOfASuperclass) {
    const std::string text = "open class Base\nclass Repo : Base()\nopen class Cache\n"
                             "class Store : Cache()\nfun Base.find(): Cache = Cache()\n"
                             "fun f(r: Repo) {\n  fun Repo.find(): Store = Store()\n"
                             "  val x = r.find()\n}\n"
                             "fun g(r: Repo) { val y = r.find() }\n";
    EXPECT_NE(at(text, "x ="), "Cache");
    EXPECT_EQ(at(text, "y ="), "Cache") << "outside the function, the superclass's one";
}

// Each function's local extension is found where it is declared, not by
// reading every other function's: four times the functions, four times the
// work. Hand-built, so the count is the lookup's alone.
TEST(TypesExtensions, LocalExtensionsCostWhatTheirFunctionsDo) {
    using namespace types;
    const auto steps = [](int functions) {
        TypeStore s;
        Builtins builtins;
        builtins.open_classes = true;
        Solver solver(s, kDefaultBudget, builtins);
        const auto repo = s.intern("Repo");
        const auto find = s.intern("find");
        (void)solver.klass(repo);
        solver.extended(find);
        solver.add(types::test::eq(solver.extension(repo, find), s.prim("Cache")));
        std::vector<TermId> read;
        for (int i = 0; i < functions; ++i) {
            solver.enter_function();
            solver.local_extension(repo, find);
            read.push_back(s.fresh_var(0));
            solver.add_read(s.nominal(repo), find, read.back(), types::test::here());
            solver.leave_function();
        }
        solver.finish();
        EXPECT_FALSE(solver.exhausted());
        for (const auto r : read) {
            EXPECT_EQ(types::test::show(s, solver, r), "unknown") << "its own local one hides it";
        }
        return static_cast<double>(solver.steps());
    };
    EXPECT_LT(steps(4000) / steps(1000), 4.5);
}

} // namespace
