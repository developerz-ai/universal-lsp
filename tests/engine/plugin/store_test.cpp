#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/plugin/store.hpp"
#include "engine/plugin/tree.hpp"
#include "plugin_fixture.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace ulsp::plugin {
namespace {

namespace fs = std::filesystem;

std::string lock_of(const std::string& name, const std::string& content) {
    return render_lockfile({{{.name = name,
                              .git = "https://example.com/" + name,
                              .ref = "v1.0.0",
                              .commit = std::string(40, '1'),
                              .content = content}}});
}

/// A workspace pinning `name`, and a store holding `manifest_name` under that pin.
struct Project {
    Project(const std::string& name, const std::string& manifest_name)
        : content(content_hash({{"plugin.lua", test::manifest(manifest_name)}})) {
        fs::create_directories(root());
        std::ofstream(root() / "ulsp.lock", std::ios::binary) << lock_of(name, content);
        fs::create_directories(stored());
        std::ofstream(stored() / "plugin.lua", std::ios::binary) << test::manifest(manifest_name);
    }

    fs::path root() const { return scratch.path() / "project"; }

    fs::path store() const { return scratch.path() / "store"; }

    fs::path stored() const { return store() / content.substr(7); }

    test::TempDir scratch;
    std::string content;
};

template <class E = core::PluginError>
std::string error_of(const Project& project) {
    try {
        (void)load_locked_plugins(project.root(), project.store(), test::options());
    } catch (const E& e) {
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
              project.stored());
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
    EXPECT_NE(
        error.find("plugin 'toy' (" + project.content + ") is pinned but not in the plugin store"),
        std::string::npos)
        << error;
    EXPECT_NE(error.find("run `ulsp plugin install` in "), std::string::npos) << error;
}

// Bytes that are not the pinned ones never reach the Lua loader, however valid.
TEST(EnginePluginStore, AnEditedStoreIsRefusedBeforeItsManifestIsRead) {
    const Project project("toy", "toy");
    std::ofstream(project.stored() / "plugin.lua", std::ios::binary)
        << test::manifest("toy", "  -- edited\n");
    const std::string error = error_of<core::IntegrityError>(project);
    EXPECT_NE(error.find("plugin 'toy': the plugin store's " + project.stored().generic_string() +
                         " holds sha256:"),
              std::string::npos)
        << error;
    EXPECT_NE(error.find("not the " + project.content + " that is pinned"), std::string::npos);
    EXPECT_NE(error.find("delete that directory and run `ulsp plugin install`"), std::string::npos);

    // An added file changes the hash as well.
    std::ofstream(project.stored() / "plugin.lua", std::ios::binary) << test::manifest("toy");
    EXPECT_EQ(load_locked_plugins(project.root(), project.store(), test::options()).size(), 1U);
    std::ofstream(project.stored() / "extra.scm", std::ios::binary) << "(x)\n";
    EXPECT_THROW((void)load_locked_plugins(project.root(), project.store(), test::options()),
                 core::IntegrityError);
}

TEST(EnginePluginStore, AStoreEntryThatIsNotADirectoryIsAnIntegrityError) {
    const Project project("toy", "toy");
    fs::remove_all(project.stored());
    std::ofstream(project.stored(), std::ios::binary) << "not a directory\n";
    EXPECT_NE(error_of<core::IntegrityError>(project).find("is not a directory"),
              std::string::npos);
}

TEST(EnginePluginStore, AStoredPluginGoesThroughTheSameValidationAsAnyOther) {
    const test::TempDir dir;
    const std::string invalid = "return { name = \"toy\" }\n";
    std::ofstream(dir.path() / "ulsp.lock", std::ios::binary)
        << lock_of("toy", content_hash({{"plugin.lua", invalid}}));
    const fs::path stored =
        dir.path() / "store" / content_hash({{"plugin.lua", invalid}}).substr(7);
    fs::create_directories(stored);
    std::ofstream(stored / "plugin.lua", std::ios::binary) << invalid;
    EXPECT_THROW((void)load_locked_plugins(dir.path(), dir.path() / "store", test::options()),
                 core::PluginError);
}

TEST(EnginePluginStore, AVersion1PinIsNotLoadedUntilItIsMigrated) {
    const Project project("toy", "toy");
    std::ofstream(project.root() / "ulsp.lock", std::ios::binary)
        << "version = 1\n[plugin.toy]\ngit = \"https://example.com/toy\"\ncommit = \""
        << std::string(40, '1') << "\"\n";
    const std::string error = error_of(project);
    EXPECT_NE(error.find("plugin 'toy' is a version 1 pin, with no content hash to check it by"),
              std::string::npos)
        << error;
    EXPECT_NE(error.find("run `ulsp plugin install`"), std::string::npos) << error;
    EXPECT_THROW((void)store_dir(project.store(), load_lockfile(project.root())->plugins.at(0)),
                 core::InvariantError);
}

TEST(EnginePluginStore, APinUnderAnotherNameIsRefused) {
    const Project project("toy", "other");
    EXPECT_NE(error_of(project).find("[plugin.toy] holds a plugin named 'other'"),
              std::string::npos);
}

/// A workspace pinning two plugins with the given Lua manifests. Both must be
/// valid, hash-checked store entries; the collision is the only defect.
struct TwoPins {
    TwoPins(const std::string& a, const std::string& b) {
        const std::string ha = content_hash({{"plugin.lua", a}});
        const std::string hb = content_hash({{"plugin.lua", b}});
        std::ofstream(dir.path() / "ulsp.lock", std::ios::binary) << render_lockfile({{
            {.name = "alpha",
             .git = "https://example.com/alpha",
             .ref = "v1.0.0",
             .commit = std::string(40, '1'),
             .content = ha},
            {.name = "beta",
             .git = "https://example.com/beta",
             .ref = "v1.0.0",
             .commit = std::string(40, '2'),
             .content = hb},
        }});
        for (const auto& [hash, source] : {std::pair{ha, a}, std::pair{hb, b}}) {
            const fs::path stored = dir.path() / "store" / hash.substr(7);
            fs::create_directories(stored);
            std::ofstream(stored / "plugin.lua", std::ios::binary) << source;
        }
    }

    std::string error() const {
        try {
            (void)load_locked_plugins(dir.path(), dir.path() / "store", test::options());
        } catch (const core::ConfigError& e) {
            return e.what();
        }
        ADD_FAILURE() << "duplicate ids loaded without error";
        return {};
    }

    test::TempDir dir;
};

TEST(EnginePluginStore, DuplicateLanguageIdsAreRefusedWithTheValueAndFix) {
    const TwoPins pins(test::manifest("alpha"),
                       "return { name = \"beta\", version = \"0.1.0\", engine = \">=0.0\",\n"
                       "  languages = { { id = \"alpha\", extensions = { \".beta\" } } },\n"
                       "  grammar = { official = \"lua\" } }\n");
    const std::string error = pins.error();
    EXPECT_NE(error.find("both declare language id 'alpha'"), std::string::npos) << error;
    EXPECT_NE(error.find("give each plugin its own value in ulsp.lock"), std::string::npos)
        << error;
    EXPECT_NE(error.find("'alpha'"), std::string::npos) << error;
}

TEST(EnginePluginStore, DuplicateOfficialGrammarIdsAreRefusedWithTheValueAndFix) {
    // Different language ids, but both plugins use the same compiled-in grammar.
    const TwoPins pins(test::manifest("alpha"), test::manifest("beta"));
    const std::string error = pins.error();
    EXPECT_NE(error.find("both declare grammar id 'lua'"), std::string::npos) << error;
    EXPECT_NE(error.find("a grammar id is not a compiled grammar id"), std::string::npos) << error;
    EXPECT_NE(error.find("'lua'"), std::string::npos) << error;
}

TEST(EnginePluginStore, AnInstalledPluginCannotShadowAnOfficialOne) {
    const test::TempDir dir;
    const std::string shadow = "return { name = \"toy\", version = \"0.1.0\", engine = \">=0.0\",\n"
                               "  languages = { { id = \"toy\", extensions = { \".lua\" } } },\n"
                               "  grammar = { official = \"lua\" } }\n";
    const std::string content = content_hash({{"plugin.lua", shadow}});
    std::ofstream(dir.path() / "ulsp.lock", std::ios::binary) << lock_of("toy", content);
    fs::create_directories(dir.path() / "store" / content.substr(7));
    std::ofstream(dir.path() / "store" / content.substr(7) / "plugin.lua", std::ios::binary)
        << shadow;
    std::vector<Plugin> all = load_official_plugins(test::options());
    for (Plugin& plugin : load_locked_plugins(dir.path(), dir.path() / "store", test::options())) {
        all.push_back(std::move(plugin));
    }
    EXPECT_THROW(Registry{std::move(all)}, core::PluginError);
}

} // namespace
} // namespace ulsp::plugin
