// Which extension a call means is decided as Kotlin decides it: by scope, the
// nearest first, and by dispatch, the most derived override first; where
// the file cannot tell, unknown.
#include "solver_support.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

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
// `x.hit()` on a `Shelf?` cannot be Shelf's member, which takes no null: the
// local extension declared in the body is the one, and its dispatch is unread.
TEST(TypesExtensions, ALocalNullableExtensionIsSeenBeforeTheRead) {
    const std::string text = "class B\nclass Shelf { fun hit(): Shelf = Shelf() }\n"
                             "fun f(x: Shelf?) {\n  fun Shelf?.hit(): B = B()\n"
                             "  val y = x.hit()\n}\n";
    EXPECT_EQ(at(text, "y ="), "<none>");
}

TEST(TypesExtensions, ALocalExtensionHidesOneOfASuperclass) {
    const std::string text = "open class Base\nclass Repo : Base()\nopen class Cache\n"
                             "class Store : Cache()\nfun Base.find(): Cache = Cache()\n"
                             "fun f(r: Repo) {\n  fun Repo.find(): Store = Store()\n"
                             "  val x = r.find()\n}\n"
                             "fun g(r: Repo) { val y = r.find() }\n";
    EXPECT_NE(at(text, "x ="), "Cache");
    EXPECT_EQ(at(text, "y ="), "Cache") << "outside the function, the superclass's one";
}

// A nearer receiver ranks first only among extensions the call can take:
// `r.find()` cannot take `Repo.find(n: Int)`. A read has no arguments to
// tell, so where two seen take different ones it is unknown.
TEST(TypesExtensions, AnExtensionOfANearerReceiverIsRankedOnlyAmongTheSame) {
    const std::string head = "open class Base\nclass Repo : Base()\nopen class Cache\n"
                             "class Store : Cache()\nfun Base.find(): Cache = Cache()\n";
    const std::string reads = "fun f(r: Repo) { val x = r.find()\n val y = r.find(1) }\n";
    const std::string different = head + "fun Repo.find(n: Int): Store = Store()\n" + reads;
    EXPECT_EQ(at(different, "x ="), "<none>");
    EXPECT_NE(at(different, "y ="), "Cache");
    // The same parameter types are not the same applicability: names (`a =`),
    // defaults and varargs differ too, and a read compares none of them.
    const std::string same = head + "fun Repo.find(): Store = Store()\n" + reads;
    EXPECT_EQ(at(same, "x ="), "<none>") << "another receiver's is another overload";
    const std::string named = "open class Base\nclass Repo : Base()\nopen class Cache\n"
                              "class Store : Cache()\nfun Base.find(a: Int): Cache = Cache()\n"
                              "fun Repo.find(b: Int): Store = Store()\n"
                              "fun f(r: Repo) { val x = r.find(a = 1) }\n";
    EXPECT_EQ(at(named, "x ="), "<none>") << "only Base.find takes `a`";
    const std::string alone = head + "fun f(r: Repo) { val x = r.find() }\n";
    EXPECT_EQ(at(alone, "x ="), "Cache") << "one seen: that one";
}

// Each function's local extension is found where it is declared, not by
// reading every other function's: a read inside a function makes one check
// per receiver class searched, here one. A scan of all local extensions
// would make up to one per function, an uncounted one none: both fail.
TEST(TypesExtensions, ALocalExtensionIsFoundWithOneCheckPerRead) {
    using namespace types;
    constexpr int functions = 1000;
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
    ASSERT_FALSE(solver.exhausted());
    for (const auto r : read) {
        EXPECT_EQ(types::test::show(s, solver, r), "unknown") << "its own local one hides it";
    }
    EXPECT_EQ(solver.local_extension_checks(), std::uint64_t{functions});
}

// Whether an extension of another class is seen from a read is a walk up the
// reading class's bases: each one visited once, at its shortest distance, and
// each visit a step of the budget. Walked by route, eight layers of shared
// bases were exponential and free.
TEST(TypesExtensions, ABaseIsVisitedOncePerWalkAndCharged) {
    using namespace types;
    constexpr int layers = kMaxBaseDepth;
    constexpr int width = 3;
    const auto steps = [](bool shared_bases) {
        TypeStore s;
        Builtins builtins;
        builtins.open_classes = true;
        Solver solver(s, kDefaultBudget, builtins);
        const auto repo = s.intern("Repo");
        const auto find = s.intern("find");
        (void)solver.klass(repo);
        solver.extended(find);
        const auto other = s.intern("Other");
        (void)solver.klass(other);
        solver.enter_class(other);
        solver.add(types::test::eq(solver.extension(repo, find), s.prim("Store")));
        solver.leave_class();
        std::vector<Sym> below;
        for (int layer = 0; shared_bases && layer < layers; ++layer) {
            std::vector<Sym> here;
            for (int i = 0; i < width; ++i) {
                here.push_back(s.intern("L" + std::to_string(layer) + "_" + std::to_string(i)));
                solver.klass(here.back()).bases = below;
            }
            below = here;
        }
        const auto user = s.intern("User");
        solver.klass(user).bases = below;
        solver.enter_class(user);
        const auto read = s.fresh_var(0);
        solver.add_read(s.nominal(repo), find, read, types::test::here());
        solver.leave_class();
        solver.finish();
        EXPECT_FALSE(solver.exhausted());
        EXPECT_NE(types::test::show(s, solver, read), "Store") << "Other's, not seen from User";
        return solver.steps();
    };
    const auto plain = steps(false);
    const auto shared = steps(true);
    constexpr std::uint64_t bases = std::uint64_t{layers} * width;
    EXPECT_GE(shared, plain + bases) << "every base visited is charged";
    EXPECT_LE(shared, plain + 4 * (bases + 1)) << "and visited once per walk, not per route";
}

} // namespace
