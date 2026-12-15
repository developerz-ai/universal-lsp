// Forge archives built in-process for the `ulsp plugin` suites: what
// `git archive` writes (a pax global header carrying the commit id, then the
// files under one top-level directory), gzipped. No git, no network.
#ifndef ULSP_TESTS_ENGINE_INSTALL_PLUGIN_ARCHIVE_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_INSTALL_PLUGIN_ARCHIVE_FIXTURE_HPP

#include "../plugin/plugin_fixture.hpp"
#include "../update/release_builder.hpp"
#include "engine/install/plugin_install.hpp"
#include "engine/install/plugin_tree.hpp"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {

using Files = std::vector<std::pair<std::string, std::string>>;

/// Tar entries of `type` without the end-of-archive blocks.
inline std::string entries(const Files& files, char type = '0') {
    std::string tar = tar_of(files, type);
    tar.resize(tar.size() - 1024);
    return tar;
}

inline std::string end_of_archive() {
    return std::string(1024, '\0');
}

/// One pax record: `<length> <key>=<value>\n`, the length counting itself.
inline std::string pax_record(const std::string& key, const std::string& value) {
    const std::size_t rest = key.size() + value.size() + 3; // space, '=', '\n'
    std::size_t length = rest + 1;
    while (std::to_string(length).size() + rest != length) {
        ++length;
    }
    return std::to_string(length) + " " + key + "=" + value + "\n";
}

/// The tar of `files` under `top/`, cut from `commit` (empty: no pax header).
inline std::string forge_tar(const std::string& commit, const Files& files,
                             const std::string& top = "toy-1.0.0") {
    std::string tar;
    if (!commit.empty()) {
        tar += entries({{"pax_global_header", pax_record("comment", commit)}}, 'g');
    }
    tar += entries({{top + "/", ""}}, '5');
    Files under;
    for (const auto& [path, bytes] : files) {
        under.emplace_back(top + "/" + path, bytes);
    }
    return tar + entries(under) + end_of_archive();
}

inline std::string forge_archive(const std::string& commit, const Files& files) {
    return gzip_stored(forge_tar(commit, files));
}

/// A valid plugin named `name` serving `.<name>` files.
inline Files plugin_files(const std::string& name, const std::string& tags = "(identifier) @n\n") {
    return {{"plugin.lua", manifest(name)}, {"queries/tags.scm", tags}};
}

inline std::string content_of(Files files) {
    std::vector<install::TreeFile> tree;
    for (auto& [path, bytes] : files) {
        tree.push_back({path, bytes});
    }
    return install::content_hash(tree);
}

/// URL → body; every request is recorded, an unknown URL is a 404.
struct FakeForge {
    std::map<std::string, std::string> routes;
    std::vector<std::string> requests;

    install::Fetch fetch() {
        return [this](const std::string& url) -> core::Result<std::string> {
            requests.push_back(url);
            const auto it = routes.find(url);
            if (it == routes.end()) {
                return core::fail(core::IoError("test::FakeForge", "HTTP 404", "add the route"));
            }
            return it->second;
        };
    }
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_INSTALL_PLUGIN_ARCHIVE_FIXTURE_HPP
