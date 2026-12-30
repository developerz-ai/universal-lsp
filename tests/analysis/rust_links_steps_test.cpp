// What RustLinks reads of a file is read once for all that ask, counted in steps (steps.hpp): the
// root of a crate was gone through for each module that a path names, a hub for each of its names,
// and a file for each function with a `use` of its own.
#include "rust_files.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

namespace {

using namespace ulsp::analysis;
using test::Given;
using test::kEdition2021;
using test::Sources;
using ulsp::test::growth;
using ulsp::test::linear;
using ulsp::test::steps_of;

const std::string kTill = "pub struct T;\n";

/// The steps that all `use`s of a `T` take in the files called `src/user...`: each leads to that of
/// src/till.rs.
std::uint64_t steps_of_the_users(Sources files) {
    files.emplace("Cargo.toml", kEdition2021);
    files["src/lib.rs"] += "pub mod till;\n";
    files["src/till.rs"] = kTill;
    Given given(files);
    resolve::RustLinks links(given);
    std::uint64_t wrong = 0;
    const auto steps = steps_of([&] {
        for (const auto& [path, text] : files) {
            if (!path.starts_with("src/user")) {
                continue;
            }
            const auto file = *given.file(path);
            const auto& facts = *given.facts(file);
            for (std::uint32_t row = 0; row < facts.imports.size(); ++row) {
                if (facts.str(facts.imports.spec[row]).ends_with("::T")) {
                    const auto taken = links.taken(file, row, "T");
                    wrong += taken.defs.size() == 1 && !taken.untold && !taken.outside ? 0U : 1U;
                }
            }
        }
    });
    EXPECT_EQ(wrong, 0U);
    return steps;
}

/// `mod`s of the root for each `what` + number.
std::string modules(int count, const std::string& what) {
    std::string out;
    for (int i = 0; i < count; ++i) {
        out += "pub mod " + what + std::to_string(i) + ";\n";
    }
    return out;
}

TEST(RustLinksSteps, TheRootIsNotReadForEachOfItsModules) {
    const auto cost = [](int count) {
        Sources files{{"src/lib.rs", modules(count, "low") + modules(count, "user")}};
        for (int i = 0; i < count; ++i) {
            const auto n = std::to_string(i);
            files["src/low" + n + ".rs"] = "pub use crate::till::T;\n";
            files["src/user" + n + ".rs"] = "use crate::low" + n + "::T;\n";
        }
        return steps_of_the_users(files);
    };
    EXPECT_LE(growth(cost, 60), linear);
}

TEST(RustLinksSteps, AHubIsNotReadForEachOfItsNames) {
    const auto cost = [](int count) {
        Sources files{
            {"src/lib.rs", "pub mod hub;\n" + modules(count, "low") + modules(count, "user")}};
        for (int i = 0; i < count; ++i) {
            const auto n = std::to_string(i);
            files["src/hub.rs"] += "pub use crate::low" + n + ";\n";
            files["src/low" + n + ".rs"] = "pub use crate::till::T;\n";
            files["src/user" + n + ".rs"] = "use crate::hub::low" + n + "::T;\n";
        }
        return steps_of_the_users(files);
    };
    EXPECT_LE(growth(cost, 60), linear);
}

TEST(RustLinksSteps, AHubOfGlobsIsReadOnce) {
    const auto cost = [](int count) {
        Sources files{
            {"src/lib.rs", "pub mod hub;\n" + modules(count, "low") + modules(count, "user")}};
        for (int i = 0; i < count; ++i) {
            const auto n = std::to_string(i);
            files["src/hub.rs"] += "pub use crate::low" + n + "::*;\n";
            files["src/low" + n + ".rs"] =
                i + 1 == count ? "pub use crate::till::T;\n" : "pub fn f" + n + "() {}\n";
            files["src/user" + n + ".rs"] = "use crate::hub::T;\n";
        }
        return steps_of_the_users(files);
    };
    EXPECT_LE(growth(cost, 60), linear);
}

TEST(RustLinksSteps, AFileIsNotReadForEachOfItsFunctions) {
    const auto cost = [](int count) {
        Sources files{{"src/lib.rs", "pub mod user;\n"}};
        for (int i = 0; i < count; ++i) {
            files["src/user.rs"] += "pub fn one" + std::to_string(i) +
                                    "() {\n    use crate::till;\n    {\n        use till::T;\n    "
                                    "}\n}\n";
        }
        return steps_of_the_users(files);
    };
    EXPECT_LE(growth(cost, 60), linear);
}

} // namespace
