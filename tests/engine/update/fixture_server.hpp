// A loopback HTTP/1.1 server for the update client's tests: canned responses by
// path, served from one background thread. Tests only — the product never
// listens on a socket.
#ifndef ULSP_TESTS_ENGINE_UPDATE_FIXTURE_SERVER_HPP
#define ULSP_TESTS_ENGINE_UPDATE_FIXTURE_SERVER_HPP

#include <asio/connect.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/post.hpp>
#include <asio/read_until.hpp>
#include <asio/write.hpp>

#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ulsp::test {

struct Route {
    int status = 200;
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers = {};
    /// Send the body with Transfer-Encoding: chunked, in chunks of this size.
    std::optional<std::size_t> chunk_size = {};
    /// Declare the full length but close after this many body bytes.
    std::optional<std::size_t> truncate_at = {};
    /// Accept the request and never answer it, the connection open.
    bool stall = false;
    /// Run on the server's thread before the answer goes out: what happens meanwhile.
    std::function<void()> meanwhile = {};
};

class FixtureServer {
public:
    FixtureServer() : acceptor_(io_, {asio::ip::make_address("127.0.0.1"), 0}) {
        accept();
        thread_ = std::jthread([this] { io_.run(); });
    }

    ~FixtureServer() {
        io_.stop();
        thread_.join();
    }

    FixtureServer(const FixtureServer&) = delete;
    FixtureServer& operator=(const FixtureServer&) = delete;
    FixtureServer(FixtureServer&&) = delete;
    FixtureServer& operator=(FixtureServer&&) = delete;

    void set(const std::string& path, Route route) {
        const std::scoped_lock lock(mutex_);
        routes_[path] = std::move(route);
    }

    std::string url(const std::string& path) const {
        return "http://127.0.0.1:" + std::to_string(acceptor_.local_endpoint().port()) + path;
    }

    /// Ends the connections of every `stall`ed route: whoever waits there goes on.
    void hang_up() {
        asio::post(io_, [this] {
            for (asio::ip::tcp::socket& socket : stalled_) {
                // Not closed alone: a process the test started meanwhile holds it as well.
                std::error_code ignored;
                socket.shutdown(asio::ip::tcp::socket::shutdown_both, ignored);
            }
            stalled_.clear();
        });
    }

    int hits(const std::string& path) const {
        const std::scoped_lock lock(mutex_);
        const auto it = hits_.find(path);
        return it == hits_.end() ? 0 : it->second;
    }

private:
    void accept() {
        acceptor_.async_accept([this](std::error_code error, asio::ip::tcp::socket socket) {
            if (error) {
                return;
            }
            serve(socket);
            accept();
        });
    }

    void serve(asio::ip::tcp::socket& socket) {
        std::string request;
        std::error_code error;
        asio::read_until(socket, asio::dynamic_buffer(request), "\r\n\r\n", error);
        if (error) {
            return;
        }
        const std::size_t space = request.find(' ');
        const std::string path =
            request.substr(space + 1, request.find(' ', space + 1) - space - 1);
        Route route{404, "not found"};
        {
            const std::scoped_lock lock(mutex_);
            ++hits_[path];
            if (const auto it = routes_.find(path); it != routes_.end()) {
                route = it->second;
            }
        }
        if (route.stall) {
            stalled_.push_back(std::move(socket));
            return;
        }
        if (route.meanwhile) {
            route.meanwhile();
        }
        std::string out = "HTTP/1.1 " + std::to_string(route.status) + " X\r\n";
        for (const auto& [name, value] : route.headers) {
            out += name + ": " + value + "\r\n";
        }
        if (route.chunk_size) {
            out += "Transfer-Encoding: chunked\r\n\r\n";
            for (std::size_t at = 0; at < route.body.size(); at += *route.chunk_size) {
                const std::string chunk = route.body.substr(at, *route.chunk_size);
                std::ostringstream size;
                size << std::hex << chunk.size();
                out += size.str() + "\r\n" + chunk + "\r\n";
            }
            out += "0\r\n\r\n";
        } else {
            out += "Content-Length: " + std::to_string(route.body.size()) + "\r\n\r\n";
            out += route.body.substr(0, route.truncate_at.value_or(route.body.size()));
        }
        asio::write(socket, asio::buffer(out), error);
        socket.shutdown(asio::ip::tcp::socket::shutdown_both, error);
    }

    asio::io_context io_;
    asio::ip::tcp::acceptor acceptor_;
    std::vector<asio::ip::tcp::socket> stalled_;
    mutable std::mutex mutex_;
    std::map<std::string, Route> routes_;
    std::map<std::string, int> hits_;
    std::jthread thread_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_UPDATE_FIXTURE_SERVER_HPP
