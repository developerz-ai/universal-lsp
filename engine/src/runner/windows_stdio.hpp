// Redirected standard streams can be synchronous even when they are pipes.
// Workers copy between them and this process's overlapped I/O endpoints.
#ifndef ULSP_ENGINE_SRC_RUNNER_WINDOWS_STDIO_HPP
#define ULSP_ENGINE_SRC_RUNNER_WINDOWS_STDIO_HPP

#if defined(_WIN32)
#include "transport/stream_connection.hpp"

#include <thread>

namespace ulsp::runner {

class WindowsStdio {
public:
    explicit WindowsStdio(asio::io_context& io);
    ~WindowsStdio();
    WindowsStdio(const WindowsStdio&) = delete;
    WindowsStdio& operator=(const WindowsStdio&) = delete;

    transport::NativeStream input;
    transport::NativeStream output;

private:
    std::jthread from_stdin_;
    std::jthread to_stdout_;
};

} // namespace ulsp::runner

#endif // _WIN32
#endif // ULSP_ENGINE_SRC_RUNNER_WINDOWS_STDIO_HPP
