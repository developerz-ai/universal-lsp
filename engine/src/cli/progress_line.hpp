// How far an index has got, on a terminal: one line on stderr, written over in place and
// gone before anything else is printed. A build of minutes that says nothing looks hung.
#ifndef ULSP_ENGINE_SRC_CLI_PROGRESS_LINE_HPP
#define ULSP_ENGINE_SRC_CLI_PROGRESS_LINE_HPP

#include "engine/core/clock.hpp"

#include <chrono>
#include <cstddef>
#include <mutex>
#include <ostream>
#include <string>
#include <string_view>

namespace ulsp::cli {

class ProgressLine {
public:
    /// Often enough to be seen moving; what is done sooner than this shows nothing.
    static constexpr std::chrono::milliseconds interval{200};

    ProgressLine(std::ostream& out, const core::Clock& clock)
        : out_(out), clock_(clock), next_(clock.now() + interval) {}

    ~ProgressLine() { clear(); }

    ProgressLine(const ProgressLine&) = delete;
    ProgressLine& operator=(const ProgressLine&) = delete;
    ProgressLine(ProgressLine&&) = delete;
    ProgressLine& operator=(ProgressLine&&) = delete;

    /// `done` of `known` files are read. Thread-safe.
    void files(std::size_t done, std::size_t known) {
        show("indexing: ", done, known, done == known ? ", now what they refer to" : "");
    }

    /// A search for names is at file `done` of `known`. Thread-safe.
    void names(std::size_t done, std::size_t known) {
        show("looking for names: ", done, known, "");
    }

    void clear() {
        const std::scoped_lock lock(mutex_);
        if (width_ != 0) {
            write({});
            out_ << '\r' << std::flush;
        }
    }

private:
    void show(std::string_view what, std::size_t done, std::size_t known, std::string_view then) {
        const std::scoped_lock lock(mutex_);
        const auto now = clock_.now();
        if (now < next_) {
            return;
        }
        next_ = now + interval;
        write(std::string(what) + std::to_string(done) + " of " + std::to_string(known) + " files" +
              std::string(then));
    }

    /// Spaces, not an escape sequence: an older Windows console prints those.
    void write(const std::string& text) {
        const std::size_t rest = width_ > text.size() ? width_ - text.size() : 0;
        out_ << '\r' << text << std::string(rest, ' ') << std::flush;
        width_ = text.size();
    }

    std::ostream& out_;
    const core::Clock& clock_;
    std::mutex mutex_;
    std::chrono::steady_clock::time_point next_;
    std::size_t width_ = 0;
};

} // namespace ulsp::cli

#endif // ULSP_ENGINE_SRC_CLI_PROGRESS_LINE_HPP
