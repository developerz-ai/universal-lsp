// What reading a workspace's `ulsp.toml` costs, counted in steps (steps.hpp): a repository writes
// it, up to the size limit of a configuration file.
#include "engine/workspace/config.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

namespace ulsp::test {
namespace {

std::uint64_t reading(const std::string& toml) {
    return steps_of([&] { (void)workspace::Config::parse(toml, "ulsp.toml", "", ""); });
}

TEST(EngineConfigSteps, AKeyIsNotComparedWithEachBeforeIt) {
    const auto cost = [](int keys) {
        std::string toml = "[languages]\n";
        for (int i = 0; i < keys; ++i) {
            toml += "\"src/" + std::to_string(i) + "/*.x\" = \"python\"\n";
        }
        return reading(toml);
    };
    EXPECT_LE(growth(cost, 250), linear);
}

TEST(EngineConfigSteps, ANameInMayUseIsNotComparedWithEachLayer) {
    const auto cost = [](int layers) {
        std::string toml;
        for (int i = 0; i < layers; ++i) {
            const std::string name = std::to_string(i);
            toml += "[layers.l" + name + "]\npaths = [\"" + name + "/\"]\nmay_use = [\"l" +
                    std::to_string(layers - 1 - i) + "\"]\n";
        }
        return reading(toml);
    };
    EXPECT_LE(growth(cost, 250), linear);
}

} // namespace
} // namespace ulsp::test
