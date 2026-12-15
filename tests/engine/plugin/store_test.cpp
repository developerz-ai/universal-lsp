#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/plugin/store.hpp"
#include "plugin_fixture.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace ulsp::plugin {
namespace {

namespace fs = std::filesystem;

const std::string content_a = "sha256:" + std::string(64, 'a');

std::string lock_of(const std::string& name, const std::string& content) {
    return render_lockfile({{{.name = name,
                              .git = "https://example.com/" + name,
                              .ref = "v1.0.0",
                              .commit = std::string(40, '1'),
                              .content = content}}});
}

/// A workspace pinning `name`, and a store holding `manifest_name` under that pin.
struct Project {
    Project(const std::string& name, const std::string& manifest_name) {
        fs::create_directories(root());
        std::ofstream(root() / "ulsp.lock") << lock_of(name, content_a);
        const fs::path dir = store() / std::string(64, 'a');
        fs::create_directories(dir);
        std::ofstream(dir / "plugin.lua") << test::manifest(manifest_name);
    }

    fs::path root() const { return scratch.path() / "project"; }

    fs::path store() const { return scratch.path() / "store"; }

    test::TempDir scratch;
};

std::string error_of(const Project& project) {
    try {
        (void)load_locked_plugins(project.root(), project.store(), test::options());
    } catch (const core::PluginError& e) {
        return e.what();
    }
    ADD_FAILURE() << "loaded without error";
    return {};
}

TEST(EnginePluginStore, NoLockfileIsNoPlugins) {
    const test::TempDir dir;
    EXPECT_TRUE(load_locked_plugins(dir.path(), dir.path() / "store", test::options()).empty());
}

TEST(EnginePluginStore, LoadsAPinnedPluginFromTheStoreByContentHash) {
    const Project project("toy", "toy");
    EXPECT_EQ(store_dir(project.store(), load_lockfile(project.root())->plugins.at(0)),
              project.store() / std::string(64, 'a'));
    const std::vector<Plugin> plugins =
        load_locked_plugins(project.root(), project.store(), test::options());
    ASSERT_EQ(plugins.size(), 1U);
    EXPECT_EQ(plugins[0].manifest.name, "toy");

    // Beside the official set it is one more plugin, scoped to its own files.
    std::vector<Plugin> all = load_official_plugins(test::options());
    all.push_back(plugins[0]);
    const Registry registry(std::move(all));
    ASSERT_TRUE(registry.for_path("src/a.toy").has_value());
    EXPECT_EQ(registry.for_path("src/a.toy")->plugin->manifest.name, "toy");
    EXPECT_EQ(registry.for_path("src/a.lua")->plugin->manifest.name, "lua");
}

TEST(EnginePluginStore, APinTheStoreLacksNamesTheCommandThatFetchesIt) {
    const Project project("toy", "toy");
    fs::remove_all(project.store());
    const std::string error = error_of(project);
    EXPECT_NE(error.find("plugin 'toy' (" + content_a + ") is pinned but not in the plugin store"),
              std::string::npos)
        << error;
    EXPECT_NE(error.find("run `ulsp plugin install` in "), std::string::npos) << error;
}

TEST(EnginePluginStore, AStoredPluginGoesThroughTheSameValidationAsAnyOther) {
    const Project project("toy", "toy");
    std::ofstream(project.store() / std::string(64, 'a') / "plugin.lua")
        << "return { name = \"toy\" }\n";
    EXPECT_THROW((void)load_locked_plugins(project.root(), project.store(), test::options()),
                 core::PluginError);
}

TEST(EnginePluginStore, APinUnderAnotherNameIsRefused) {
    const Project project("toy", "other");
    EXPECT_NE(error_of(project).find("[plugin.toy] holds a plugin named 'other'"),
              std::string::npos);
}

TEST(EnginePluginStore, AnInstalledPluginCannotShadowAnOfficialOne) {
    const Project project("toy", "toy");
    std::ofstream(project.store() / std::string(64, 'a') / "plugin.lua")
        << "return { name = \"toy\", version = \"0.1.0\", engine = \">=0.0\",\n"
           "  languages = { { id = \"toy\", extensions = { \".lua\" } } },\n"
           "  grammar = { official = \"lua\" } }\n";
    std::vector<Plugin> all = load_official_plugins(test::options());
    for (Plugin& plugin : load_locked_plugins(project.root(), project.store(), test::options())) {
        all.push_back(std::move(plugin));
    }
    EXPECT_THROW(Registry{std::move(all)}, core::PluginError);
}

} // namespace
} // namespace ulsp::plugin
