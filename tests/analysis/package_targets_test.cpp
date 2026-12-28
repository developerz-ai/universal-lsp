// The file that a name of a package stands for, on packages made at random: one that Node takes, if
// not for each import then for some, as whether `import`, `require` or `types` is met is not known
// here. `taken` is Node's rule in a few lines; on 3,000 such packages Node 26.15 took the same file
// as it, imported and required.
#include "analysis/resolve/project_config.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis::resolve;

struct Branch;

/// A file, or branches under conditions; those of a list have none.
struct Value {
    std::string path;
    bool list = false;
    std::vector<Branch> branches;
};

struct Branch {
    std::string_view condition;
    Value value;
};

Value made(std::mt19937& random, int depth, int& files) {
    Value out;
    if (depth == 0 || random() % 3 == 0) {
        out.path = "./f" + std::to_string(files++) + ".ts";
        return out;
    }
    if (random() % 4 == 0) {
        out.list = true;
        for (auto left = 1 + random() % 3; left > 0; --left) {
            out.branches.push_back({"", made(random, depth - 1, files)});
        }
        return out;
    }
    std::array<std::string_view, 7> names{"dev",    "browser", "acme", "default",
                                          "import", "require", "types"};
    for (std::size_t i = names.size() - 1; i > 0; --i) {
        std::swap(names.at(i), names.at(random() % (i + 1)));
    }
    for (const auto name : names) {
        if (random() % 2 == 0) {
            out.branches.push_back({name, made(random, depth - 1, files)});
        }
    }
    return out;
}

std::string text(const Value& value) {
    if (!value.path.empty()) {
        return '"' + value.path + '"';
    }
    std::string out;
    for (const auto& [condition, inner] : value.branches) {
        out += out.empty() ? "" : ", ";
        out += value.list ? "" : '"' + std::string(condition) + "\": ";
        out += text(inner);
    }
    return value.list ? "[" + out + "]" : "{" + out + "}";
}

/// Of what is not known here, `import`, `require` and `types` are met as the bits of `met` say;
/// `acme` never is.
std::optional<std::string> taken(const Value& value, unsigned met) {
    if (!value.path.empty()) {
        return value.path.substr(2);
    }
    for (const auto& [condition, inner] : value.branches) {
        const bool goes_in = condition == "import"    ? (met & 1U) != 0
                             : condition == "require" ? (met & 2U) != 0
                             : condition == "types"   ? (met & 4U) != 0
                                                      : condition != "acme";
        if (goes_in) {
            if (auto path = taken(inner, met)) {
                return path;
            }
        }
    }
    return std::nullopt;
}

/// What a project that names `dev` and `browser` tries first for a package with these `exports`.
Choice first_of(ProjectConfig& config, const std::string& exports) {
    TsConfig project;
    project.conditions = {"dev", "browser"};
    const auto json = R"({"name": "p", "exports": {".": )" + exports + "}}";
    EXPECT_TRUE(config.set("package.json", json).has_value()) << json;
    return choices(config.package_named("p")->exports.at(0), project).front();
}

TEST(PackageTargets, TheFirstIsOneThatNodeTakes) {
    std::mt19937 random(7); // the same packages each time
    int compared = 0;
    int certain = 0; // those of which it takes the same file whatever is met
    for (int i = 0; i < 10'000; ++i) {
        int files = 0;
        const Value value = made(random, 3, files);
        std::set<std::string> each;
        for (unsigned met = 0; met < 8; ++met) {
            if (const auto path = taken(value, met)) {
                each.insert(*path);
            }
        }
        if (each.empty()) {
            continue; // Node refuses it, and a guess is no wrong answer to that
        }
        ProjectConfig config("");
        const auto first = first_of(config, text(value));
        ASSERT_TRUE(each.contains(first.target->path)) << first.target->path << "\n" << text(value);
        ASSERT_EQ(first.unmet, 0) << text(value);
        ++compared;
        certain += each.size() == 1 ? 1 : 0;
    }
    EXPECT_GT(compared, 5000);
    EXPECT_GT(certain, 2000);
}

TEST(PackageTargets, OfThoseThatNodeMayTakeTheImportedOneIsFirst) {
    const std::vector<std::pair<std::string, std::string>> cases{
        {R"({"require": {"dev": "./a.ts"}, "import": {"dev": "./b.ts"}})", "b.ts"},
        {R"({"require": "./a.ts", "import": "./b.ts"})", "b.ts"},
        {R"({"types": "./a.ts", "default": "./b.ts"})", "b.ts"},
        {R"({"node": {"import": "./a.ts"}, "import": "./b.ts"})", "b.ts"},
        // Where `import` is met `default` has led to a file already.
        {R"({"default": {"import": "./a.ts"}, "import": "./b.ts"})", "a.ts"},
        {R"({"types": {"import": "./a.ts"}, "import": {"types": "./b.ts"}})", "a.ts"},
        {R"({"import": [{"acme": "./a.ts"}], "default": {"import": "./b.ts"}})", "b.ts"},
        {R"([null, {"require": "./a.ts"}, "./b.ts"])", "b.ts"}};
    for (const auto& [exports, expected] : cases) {
        ProjectConfig config("");
        EXPECT_EQ(first_of(config, exports).target->path, expected) << exports;
    }
}

TEST(PackageTargets, ManyUnderConditionsThatNobodyNamesPushNoOtherOut) {
    std::string many = R"({"dev": {"import": "./a.ts")";
    for (int i = 0; i < 40; ++i) {
        const auto n = std::to_string(i);
        many += R"(, "other)" + n + R"(": "./f)" + n + R"(.ts")";
    }
    ProjectConfig config("");
    const auto first = first_of(config, many + "}}");
    EXPECT_EQ(first.target->path, "a.ts");
    EXPECT_EQ(first.unmet, 0);
    EXPECT_EQ(config.package_named("p")->exports.at(0).targets.size(), 32U);
}

} // namespace
