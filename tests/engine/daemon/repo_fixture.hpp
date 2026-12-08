// Generated repositories for the daemon suites: a chain of TypeScript modules
// (each imports the previous one and calls it), named so two repos never share
// a symbol — which is what the cross-talk tests look for.
#ifndef ULSP_TESTS_ENGINE_DAEMON_REPO_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_DAEMON_REPO_FIXTURE_HPP

#include "engine/core/error.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>

namespace ulsp::test {

inline void write_file(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}

/// `files` modules `src/<dir>/<prefix>_<i>.ts`, ten per directory. Module i
/// exports `<prefix>Fn<i>` and calls `<prefix>Fn<i-1>` imported from module
/// i-1; `package.json` names the package `<prefix>-pkg`.
inline void make_chain_repo(const std::filesystem::path& root, const std::string& prefix,
                            int files) {
    write_file(root / "package.json", R"({"name":")" + prefix + R"(-pkg","version":"1.0.0"})");
    const auto dir = [&](int i) { return "src/d" + std::to_string(i / 10); };
    for (int i = 0; i < files; ++i) {
        std::string text;
        if (i > 0) {
            const std::string prev = prefix + "_" + std::to_string(i - 1);
            const std::string from =
                dir(i - 1) == dir(i) ? "./" : "../" + dir(i - 1).substr(4) + "/";
            text.append("import { ").append(prefix).append("Fn").append(std::to_string(i - 1));
            text.append(" } from \"").append(from).append(prev).append("\";\n\n");
        }
        text += "/** Step " + std::to_string(i) + " of the " + prefix + " chain. */\n";
        text += "export function " + prefix + "Fn" + std::to_string(i) + "(n: number): number {\n";
        text += i > 0 ? "  return " + prefix + "Fn" + std::to_string(i - 1) + "(n) + 1;\n"
                      : "  return n;\n";
        text += "}\n";
        write_file(root / dir(i) / (prefix + "_" + std::to_string(i) + ".ts"), text);
    }
}

/// Polls `done` until it holds or `timeout` passes: for waiting on another
/// process, which no injected clock can drive. True when it held.
inline bool wait_until(const std::function<bool()>& done,
                       std::chrono::milliseconds timeout = std::chrono::seconds{30}) {
    const auto until = std::chrono::steady_clock::now() + timeout;
    while (!done()) {
        if (std::chrono::steady_clock::now() >= until) {
            return false;
        }
        std::this_thread::yield();
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    return true;
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_DAEMON_REPO_FIXTURE_HPP
