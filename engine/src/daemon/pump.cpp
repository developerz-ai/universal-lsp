#include "daemon/pump.hpp"

#include "engine/crash/crash.hpp"

#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ulsp::daemon {
namespace {

/// A client that asks faster than the daemon takes it waits, with this much read.
constexpr std::size_t most_waiting = std::size_t{1} << 20U;

class Pump {
public:
    Pump(Relay& relay, ClientEnds& client, OwnedHandle stream)
        : relay_(relay), client_(client), stream_(std::move(stream)),
          reader_([this](const std::stop_token& stop) { read_client(stop); }),
          writer_([this](const std::stop_token& stop) { write_daemon(stop); }) {}

    ~Pump() {
        stop_worker(writer_, stream_.get());
        stop_worker(reader_, no_handle);
    }

    Pump(const Pump&) = delete;
    Pump& operator=(const Pump&) = delete;
    Pump(Pump&&) = delete;
    Pump& operator=(Pump&&) = delete;

    std::optional<int> run(const Reconnect& reconnect) {
        try {
            for (;;) {
                if (!read_daemon()) {
                    return 1;
                }
                if (const auto code = relay_.exit_code(); code || !relay_.outlives_daemon()) {
                    return code;
                }
                if (!tell(leave_daemon())) {
                    return 1;
                }
                if (!wait_for_a_question()) {
                    return 0;
                }
                go_on_at(reconnect());
            }
        } catch (const core::Error& e) {
            std::unique_lock lock(mutex_);
            const std::string told = relay_.give_up(e);
            lock.unlock();
            tell(told); // whether it still reads or not, the session is over
            throw;
        }
    }

private:
    /// Until the daemon closes; false when the client reads no more.
    bool read_daemon() {
        // The room is this thread's alone: no other one looks at what the daemon said.
        for (;;) {
            const std::size_t got = read_some(stream_.get(), relay_.room());
            if (got == 0) {
                return true;
            }
            std::unique_lock lock(mutex_);
            const std::string_view text = relay_.from_daemon(got);
            lock.unlock();
            if (!tell(text)) {
                return false;
            }
        }
    }

    bool tell(std::string_view text) { return text.empty() || client_.write(text); }

    /// Closes the stream of a daemon that is gone, once the writer is out of it. What the
    /// client is told.
    std::string leave_daemon() {
        std::unique_lock lock(mutex_);
        up_ = false;
        break_off(stream_.get());
        changed_.wait(lock, [this] { return !writing_; });
        stream_ = OwnedHandle();
        std::string told = relay_.lost();
        changed_.notify_all();
        return told;
    }

    /// False when the client left without one.
    bool wait_for_a_question() {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [this] { return relay_.needs_daemon() || relay_.nothing_more(); });
        return relay_.needs_daemon();
    }

    void go_on_at(OwnedHandle stream) {
        const std::scoped_lock lock(mutex_);
        stream_ = std::move(stream);
        relay_.resumed();
        up_ = true;
        input_closed_ = false;
        changed_.notify_all();
    }

    void read_client(const std::stop_token& stop) {
        const crash::ThreadScope thread("client reader");
        std::vector<char> buffer(transport::read_chunk);
        for (;;) {
            const std::size_t got = client_.read(buffer, stop);
            if (stop.stop_requested()) {
                return;
            }
            std::unique_lock lock(mutex_);
            if (got == 0) {
                relay_.client_ended();
                changed_.notify_all();
                return;
            }
            relay_.from_client(std::string_view(buffer.data(), got));
            changed_.notify_all();
            if (!changed_.wait(lock, stop, [this] { return relay_.waiting() < most_waiting; })) {
                return;
            }
        }
    }

    void write_daemon(const std::stop_token& stop) {
        const crash::ThreadScope thread("daemon writer");
        const auto something = [this] {
            return up_ &&
                   (!relay_.for_daemon().empty() || (relay_.nothing_more() && !input_closed_));
        };
        std::unique_lock lock(mutex_);
        while (changed_.wait(lock, stop, something)) {
            const std::string_view message = relay_.for_daemon();
            const NativeHandle stream = stream_.get();
            writing_ = true;
            lock.unlock();
            bool taken = true;
            if (message.empty()) {
                close_write(stream); // it answers what is in flight, then ends the session
            } else {
                taken = write_all(stream, message);
            }
            lock.lock();
            writing_ = false;
            if (message.empty()) {
                input_closed_ = true;
            } else if (taken) {
                relay_.sent();
            } else {
                up_ = false; // what it said last is still to be read: `run` finds the end
            }
            changed_.notify_all();
        }
    }

    Relay& relay_;
    ClientEnds& client_;
    /// Guards the relay, and with it all that follows.
    std::mutex mutex_;
    std::condition_variable_any changed_;
    OwnedHandle stream_; // changed by `run` alone, with no write under way
    bool up_ = true;     // the daemon takes messages
    bool writing_ = false;
    bool input_closed_ = false; // it knows that the client asks nothing more
    std::jthread reader_;       // last: they use the rest
    std::jthread writer_;
};

} // namespace

std::optional<int> carry(Relay& relay, ClientEnds& client, OwnedHandle stream,
                         const Reconnect& reconnect) {
    return Pump(relay, client, std::move(stream)).run(reconnect);
}

} // namespace ulsp::daemon
