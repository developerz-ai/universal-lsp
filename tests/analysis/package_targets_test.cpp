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

/// A file, `null`, or branches under conditions; those of a list have none.
struct Value {
    std::string path;
    bool null = false;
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
        out.null = random() % 5 == 0;
        out.path = out.null ? "" : "./f" + std::to_string(files++) + ".ts";
        return out;
    }
    if (random() % 4 == 0) {
        out.list = true;
        for (auto left = random() % 4; left > 0; --left) {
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
    if (value.null) {
        return "null";
    }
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
/// `acme` never is. "" is `null`, which ends the search; none is nothing met, and it goes on.
std::optional<std::string> taken(const Value& value, unsigned met) {
    if (value.null) {
        return "";
    }
    if (!value.path.empty()) {
        return value.path.substr(2);
    }
    if (value.list) { // the first that is a file; `null` when one was that, or there is none
        bool null = value.branches.empty();
        for (const auto& [condition, inner] : value.branches) {
            const auto path = taken(inner, met);
            if (path && !path->empty()) {
                return path;
            }
            null = null || path;
        }
        return null ? std::optional<std::string>("") : std::nullopt;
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
            if (const auto path = taken(value, met); path && !path->empty()) {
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
        {R"([null, {"require": "./a.ts"}, "./b.ts"])", "b.ts"},
        // `null` where a condition is met that the project names: nothing behind it is taken.
        {R"({"types": {"browser": null, "dev": "./a.ts"}, "import": "./b.ts"})", "b.ts"},
        {R"({"import": {"dev": null}, "default": "./b.ts"})", "b.ts"},
        // An entry of a list that comes to `null` ends itself alone.
        {R"([{"default": null}, "./b.ts"])", "b.ts"},
        {R"([[], "./b.ts"])", "b.ts"},
        {R"([[null], "./b.ts"])", "b.ts"},
        {R"([{"import": null, "default": "./a.ts"}, "./b.ts"])", "a.ts"},
        {R"([{"browser": null, "import": "./a.ts"}, "./b.ts"])", "b.ts"},
        // Nor does one bar more than the targets behind it in its own entry.
        {R"([{"dev": {"browser": null}, "browser": "./a.ts"}, "./b.ts"])", "b.ts"},
        {R"([{"dev": {"browser": null}, "browser": "./a.ts"}, {"browser": {"dev": "./b.ts"}}])",
         "b.ts"},
        {R"([{"dev": null, "default": "./a.ts"}, {"browser": "./b.ts"}, "./c.ts"])", "b.ts"},
        // And the list, where no other entry leads to a file: `import` is taken away.
        {R"({"import": [null, {"acme": "./a.ts"}], "types": "./b.ts", "import": "./c.ts"})",
         "b.ts"}};
    for (const auto& [exports, expected] : cases) {
        ProjectConfig config("");
        EXPECT_EQ(first_of(config, exports).target->path, expected) << exports;
    }
}

/// `text` once for each number below `n`, with that for each `#`, and a comma behind each.
std::string repeated(int n, std::string_view text) {
    std::string out;
    for (int i = 0; i < n; ++i) {
        for (const char c : text) {
            out += c == '#' ? std::to_string(i) : std::string(1, c);
        }
        out += ", ";
    }
    return out;
}

TEST(PackageTargets, ManyNullsHideNoneThatIsMet) {
    const std::vector<std::pair<std::string, std::string>> cases{
        // The same one again and again,
        {R"({"types": {"dev": [)" + repeated(200, R"({"acme": null})") +
             R"({"browser": null}], "browser": "./a.ts"}, "import": "./b.ts"})",
         "b.ts"},
        // others each time,
        {R"({"import": {)" + repeated(100, R"("other#": null)") +
             R"("browser": null, "default": "./a.ts"}, "default": "./b.ts"})",
         "b.ts"},
        // and more than are kept: what is behind them is not found, and no wrong file is.
        {R"({"import": {)" + repeated(5000, R"("other#": null)") +
             R"("browser": null, "default": "./a.ts"}, "default": "./b.ts"})",
         "b.ts"}};
    for (const auto& [exports, expected] : cases) {
        ProjectConfig config("");
        EXPECT_EQ(first_of(config, exports).target->path, expected) << exports.substr(0, 60);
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
