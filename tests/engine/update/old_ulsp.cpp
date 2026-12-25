// A ulsp of the release before this one, for session_test.cpp: the program cli/main.cpp
// wires, as an installed release sees itself, of another version, and with its releases on the
// loopback server TEST_RELEASES names, signed with the tests' key. The product has no such
// setting: what it trusts is compiled in.
#include "engine/core/stdio.hpp"
#include "engine/daemon/entry.hpp"
#include "engine/update/auto_update.hpp"
#include "engine/update/command.hpp"
#include "engine/version.h"
#include "release_builder.hpp"

#include <chrono>
#include <cstdlib>
#include <span>
#include <string_view>
#include <vector>

#define ULSP_TEXT_OF(x) #x
#define ULSP_VERSION_BEFORE(major) ULSP_TEXT_OF(major) ".0.0-old"

namespace ulsp {

// In the place of the engine's own (CMakeLists.txt says how).
const char* version_string() noexcept {
    return ULSP_VERSION_BEFORE(ULSP_VERSION_MAJOR);
}

} // namespace ulsp

namespace {

ulsp::update::Installed installed() {
    ulsp::update::Installed here = ulsp::update::this_ulsp();
    here.request.current = ulsp::update::parse_version(ulsp::version_string()).value();
    here.request.key = ulsp::test::TestSigner{}.key();
    if (const char* releases = std::getenv("TEST_RELEASES")) {
        here.request.api = releases;
    }
    here.release_build = true;
    here.container = false; // the suite may run in one
    return here;
}

} // namespace

int main(int argc, char** argv) {
    ulsp::core::use_binary_stdio();
    const std::span<char*> raw(argv, static_cast<std::size_t>(argc));
    const std::vector<std::string_view> args(raw.begin() + 1, raw.end());
    ulsp::cli::Outside outside;
    outside.updates = [] { return ulsp::update::update_standing(installed()); };
    outside.update_due = [] {
        return ulsp::update::automatic_update_due(installed(), std::chrono::system_clock::now());
    };
    outside.handlers.emplace("update", [](const auto& parsed, auto& out) {
        return ulsp::update::run_update(parsed, out, {{}, {}, ulsp::daemon::log_beside_daemon},
                                        installed());
    });
    return ulsp::daemon::run_main(args, std::move(outside));
}
