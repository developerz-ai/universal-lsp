// The `ulsp plugin` operation suites' fixture: a project, a store and a fake
// forge serving one plugin repository, `toy`, at v1.0.0 = commit 1111….
#ifndef ULSP_TESTS_ENGINE_INSTALL_PLUGIN_INSTALL_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_INSTALL_PLUGIN_INSTALL_FIXTURE_HPP

#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/install/plugin_install.hpp"
#include "engine/plugin/lockfile.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/plugin/store.hpp"
#include "plugin_archive_fixture.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace ulsp::install {

namespace fs = std::filesystem;

inline const std::string git = "https://forge.example/o/toy";
inline const std::string c1(40, '1');
inline const std::string c2(40, '2');

inline std::string by(const std::string& ref) {
    return git + "/archive/" + ref + ".tar.gz";
}

class EngineInstallPlugin : public testing::Test {
protected:
    EngineInstallPlugin() {
        fs::create_directories(env.root);
        // v1.0.0 is commit c1; the same bytes are served by commit id.
        forge.routes[by("v1.0.0")] = test::forge_archive(c1, test::plugin_files("toy"));
        forge.routes[by(c1)] = forge.routes[by("v1.0.0")];
    }

    std::string lock_text() const {
        std::ifstream in(env.root / "ulsp.lock", std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    plugin::LockedPlugin pin(const std::string& ref, const std::string& commit,
                             const test::Files& files) const {
        return {"toy", git, ref, commit, test::content_of(files)};
    }

    /// Trees in the store: its content-addressed directories, nothing else.
    std::size_t stored() const {
        std::size_t count = 0;
        std::error_code ec;
        for (fs::directory_iterator it(env.store, ec), end; !ec && it != end; it.increment(ec)) {
            count += it->path().filename().string().size() == 64 ? 1U : 0U;
        }
        return count;
    }

    /// A second repository: plugin `name`, served at HEAD from commit `commit`.
    std::string other_repo(const std::string& name, const std::string& commit,
                           const test::Files& files) {
        const std::string url = "https://forge.example/o/" + name;
        forge.routes[url + "/archive/HEAD.tar.gz"] = test::forge_archive(commit, files);
        forge.routes[url + "/archive/" + commit + ".tar.gz"] = test::forge_archive(commit, files);
        return url;
    }

    template <class E>
    std::string error_of(const std::function<void()>& run) const {
        try {
            run();
        } catch (const E& e) {
            return e.what();
        }
        ADD_FAILURE() << "no error of the expected type";
        return {};
    }

    test::TempDir dir;
    test::FakeForge forge;
    PluginEnv env{dir.path() / "project", dir.path() / "cache" / "plugins", forge.fetch(),
                  test::options()};
};

} // namespace ulsp::install

#endif // ULSP_TESTS_ENGINE_INSTALL_PLUGIN_INSTALL_FIXTURE_HPP
