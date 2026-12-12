// A real test-owned endpoint directory. Unix sun_path is much shorter than a
// normal filesystem path, so ignore TMPDIR when choosing the rendezvous.
#ifndef ULSP_TESTS_ENGINE_DAEMON_ENDPOINT_DIR_HPP
#define ULSP_TESTS_ENGINE_DAEMON_ENDPOINT_DIR_HPP

#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

namespace ulsp::test {

#if defined(_WIN32)
using EndpointDir = TempDir; // the pipe name hashes the full rendezvous path
#else
class EndpointDir {
public:
    EndpointDir() {
        std::string pattern = "/tmp/ulsp-rt-XXXXXX";
        if (::mkdtemp(pattern.data()) == nullptr) {
            throw core::IoError("test::EndpointDir",
                                "mkdtemp " + pattern + ": " +
                                    std::generic_category().message(errno),
                                "check /tmp permissions");
        }
        path_ = pattern;
    }

    ~EndpointDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    EndpointDir(const EndpointDir&) = delete;
    EndpointDir& operator=(const EndpointDir&) = delete;
    EndpointDir(EndpointDir&&) = delete;
    EndpointDir& operator=(EndpointDir&&) = delete;

    const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};
#endif

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_DAEMON_ENDPOINT_DIR_HPP
