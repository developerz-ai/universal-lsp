// A place in the engine a test can hold a thread at: closed, whoever comes
// `pass`es only once it opens. Opens itself when the test ends, however it ends.
#ifndef ULSP_TESTS_ENGINE_CORE_HOLD_HPP
#define ULSP_TESTS_ENGINE_CORE_HOLD_HPP

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace ulsp::test {

class Hold {
public:
    Hold() = default;

    ~Hold() { open(); }

    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;
    Hold(Hold&&) = delete;
    Hold& operator=(Hold&&) = delete;

    void close() {
        const std::scoped_lock lock(mutex_);
        open_ = false;
    }

    void open() {
        {
            const std::scoped_lock lock(mutex_);
            open_ = true;
        }
        changed_.notify_all();
    }

    void pass() {
        std::unique_lock lock(mutex_);
        ++held_;
        changed_.notify_all();
        EXPECT_TRUE(changed_.wait_for(lock, limit, [this] { return open_; }));
        --held_;
    }

    /// True once a thread waits here.
    bool holds() {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, limit, [this] { return !open_ && held_ != 0; });
    }

private:
    static constexpr std::chrono::seconds limit{60};

    std::mutex mutex_;
    std::condition_variable changed_;
    bool open_ = true;
    int held_ = 0;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CORE_HOLD_HPP
