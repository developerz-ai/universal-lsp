// The file that a name of a package stands for: the one that Node takes, on packages made at
// random, wherever it takes one and the same whatever is met of the conditions of which that is not
// known here. `taken` is Node's rule in a few lines; on 3,000 such packages Node 26.15 took the
// same file as it, imported and required.
#include "analysis/resolve/project_config.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis::resolve;

struct Branch;

/// A file, or branches under conditions.
struct Value {
    std::string path;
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
        out += (out.empty() ? "\"" : ", \"") + std::string(condition) + "\": " + text(inner);
    }
    return "{" + out + "}";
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

TEST(PackageTargets, AreTakenAsNodeTakesThem) {
    TsConfig project;
    project.conditions = {"dev", "browser"};
    std::mt19937 random(7); // the same packages each time
    int compared = 0;
    for (int i = 0; i < 10'000; ++i) {
        int files = 0;
        const Value value = made(random, 3, files);
        const auto expected = taken(value, 0);
        if (!expected) {
            continue; // Node refuses it, and a guess is no wrong answer to that
        }
        bool same = true;
        for (unsigned met = 1; met < 8; ++met) {
            same = same && taken(value, met) == expected;
        }
        if (!same) {
            continue;
        }
        const std::string json = R"({"name": "p", "exports": {".": )" + text(value) + "}}";
        ProjectConfig config("");
        ASSERT_TRUE(config.set("package.json", json).has_value()) << json;
        const auto* package = config.package_named("p");
        ASSERT_TRUE(package != nullptr && package->exports.size() == 1) << json;
        const auto first = choices(package->exports.front(), project).front();
        ASSERT_EQ(first.target->path, *expected) << json;
        ASSERT_EQ(first.unmet, 0) << json;
        ++compared;
    }
    EXPECT_GT(compared, 2000);
}

} // namespace
