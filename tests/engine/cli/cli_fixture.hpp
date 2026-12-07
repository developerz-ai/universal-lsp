// Runs `ulsp` verbs in-process against the polyglot fixture: a scratch copy
// of the repo, a scratch XDG cache home, captured stdout/stderr, the exit code.
#ifndef ULSP_TESTS_ENGINE_CLI_CLI_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_CLI_CLI_FIXTURE_HPP

#include "../index/index_fixture.hpp"
#include "engine/cli/cli.hpp"
#include "engine/rpc/json.hpp"

#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace ulsp::test {

struct CliRun {
    cli::Exit exit = cli::Exit::internal;
    std::string out;
    std::string err;

    rpc::JsonDoc json() const { return rpc::JsonDoc::parse(out); }
};

class CliFixture : public testing::Test {
protected:
    CliFixture() { copy_tree(ULSP_POLYGLOT_FIXTURE, repo()); }

    fs::path repo() const { return scratch_.path() / "repo"; }

    fs::path xdg() const { return scratch_.path() / "xdg"; }

    cache::CacheEnv cache_env() const {
        return {xdg().string(), (scratch_.path() / "home").string(), std::nullopt};
    }

    fs::path cache_dir() const { return cache::cache_dir_for(repo(), cache_env()); }

    CliRun run(std::vector<std::string_view> args, const std::string& stdin_text = {},
               const fs::path& cwd = {}) {
        std::istringstream in(stdin_text);
        std::ostringstream out;
        std::ostringstream err;
        const cli::CliEnv env{cwd.empty() ? repo() : cwd, cache_env(), in, out, err, clock_};
        CliRun r;
        r.exit = cli::run(args, env);
        r.out = out.str();
        r.err = err.str();
        return r;
    }

    /// Compares with tests/engine/cli/golden/<name>; ULSP_UPDATE_GOLDEN=1 rewrites it.
    static void expect_golden(const std::string& name, const std::string& actual) {
        const fs::path file = fs::path(ULSP_CLI_GOLDEN) / name;
        if (std::getenv("ULSP_UPDATE_GOLDEN") != nullptr) { // NOLINT(concurrency-mt-unsafe)
            spit(file, actual);
            return;
        }
        EXPECT_EQ(actual, slurp(file))
            << "golden " << file << " differs; regenerate with `bin/dev golden cli`";
    }

    core::SystemClock clock_;
    TempDir scratch_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CLI_CLI_FIXTURE_HPP
