// When a session's messages may start: by example, then against a model that says it in
// the plainest way there is and looks at every message each time.
#include "engine/rpc/message_order.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::rpc::Shared;
using Order = ulsp::rpc::detail::MessageOrder;
using Names = std::vector<std::string>;

/// The queue names the job.
Order::Job job(std::string name, std::optional<std::uint32_t> serial, Shared shared,
               bool ahead = false) {
    return {std::move(name), serial, {0, shared, ahead}, {}};
}

/// An order, and what it has started.
class Session {
public:
    void write(const std::string& name, std::uint32_t document) {
        order_.add(job(name, document, Shared::writes));
    }

    void read(const std::string& name, std::optional<std::uint32_t> document = std::nullopt) {
        order_.add(job(name, document, Shared::reads));
    }

    void plain(const std::string& name, std::optional<std::uint32_t> document = std::nullopt) {
        order_.add(job(name, document, Shared::untouched));
    }

    void ahead(const std::string& name) {
        order_.add(job(name, std::nullopt, Shared::untouched, true));
    }

    /// What starts now.
    Names started() {
        Names names;
        while (auto next = order_.next()) {
            names.push_back(next->queue);
            tickets_.emplace(next->queue, next->ticket);
        }
        return names;
    }

    void done(const std::string& name) { order_.done(tickets_.at(name)); }

private:
    Order order_;
    std::map<std::string, Order::Ticket> tickets_;
};

constexpr std::uint32_t a = 1;
constexpr std::uint32_t b = 2;

TEST(EngineMessageOrder, AReadWaitsForTheWritesBeforeItAndForNoLaterOne) {
    Session s;
    s.write("edit b", b);
    s.read("rename in a", a);
    s.write("edit b again", b);
    s.plain("fold");
    EXPECT_EQ(s.started(), (Names{"edit b", "edit b again", "fold"}));
    s.done("fold");
    EXPECT_EQ(s.started(), Names{});
    s.done("edit b");
    EXPECT_EQ(s.started(), Names{"rename in a"});
}

TEST(EngineMessageOrder, WritesAreWaitedForUntilTheLastIsDone) {
    Session s;
    s.write("edit a", a);
    s.write("edit b", b);
    s.read("symbols");
    EXPECT_EQ(s.started(), (Names{"edit a", "edit b"}));
    s.done("edit b");
    EXPECT_EQ(s.started(), Names{});
    s.done("edit a");
    EXPECT_EQ(s.started(), Names{"symbols"});
}

// A rename in `a` waits for an edit of `b`: an edit of `a` sent after it must not
// change the text it is about, nor may a request of the text after that edit pass it.
TEST(EngineMessageOrder, WhatFollowsAWaitingReadInItsDocumentWaitsBehindIt) {
    Session s;
    s.write("edit b", b);
    s.read("rename in a", a);
    s.write("edit a", a);
    s.plain("fold a", a);
    s.read("hover in a", a);
    s.plain("fold a again", a);
    s.plain("fold c", 3);
    EXPECT_EQ(s.started(), (Names{"edit b", "fold c"}));
    s.done("edit b");
    EXPECT_EQ(s.started(), (Names{"rename in a", "edit a", "fold a"}));
    s.done("rename in a");
    EXPECT_EQ(s.started(), Names{});
    s.done("edit a");
    EXPECT_EQ(s.started(), (Names{"hover in a", "fold a again"}));
}

TEST(EngineMessageOrder, NothingStartsBeforeTheWorkAheadOfItIsDone) {
    Session s;
    s.ahead("folders");
    s.plain("one");
    s.write("edit b", b);
    s.read("two", a);
    s.ahead("folders again");
    s.plain("three");
    EXPECT_EQ(s.started(), Names{"folders"});
    s.done("folders");
    EXPECT_EQ(s.started(), (Names{"one", "edit b", "folders again"}));
    s.done("folders again");
    EXPECT_EQ(s.started(), Names{"three"});
    s.done("edit b");
    EXPECT_EQ(s.started(), Names{"two"});
}

// The read came before the folders: it starts while they are opened, and what came after
// them still waits.
TEST(EngineMessageOrder, AReadThatWaitedStartsWhileLaterWorkRunsAhead) {
    Session s;
    s.write("edit b", b);
    s.read("rename in a", a);
    s.plain("fold a", a);
    s.ahead("folders");
    s.plain("late");
    EXPECT_EQ(s.started(), (Names{"edit b", "folders"}));
    s.done("edit b");
    EXPECT_EQ(s.started(), (Names{"rename in a", "fold a"}));
    s.plain("later");
    EXPECT_EQ(s.started(), Names{});
    s.done("folders");
    EXPECT_EQ(s.started(), (Names{"late", "later"}));
}

/// The rules of message_order.hpp, one by one, over all messages.
class Model {
public:
    void add(std::optional<std::uint32_t> serial, Shared shared, bool ahead) {
        messages_.push_back({serial, shared, ahead, State::waits});
    }

    /// Every message that starts now, in the order they came.
    std::vector<std::size_t> start() {
        std::vector<std::size_t> now;
        for (std::size_t i = 0; i < messages_.size(); ++i) {
            if (messages_[i].state == State::waits && may_start(i)) {
                messages_[i].state = State::runs;
                now.push_back(i);
            }
        }
        return now;
    }

    void done(std::size_t i) { messages_[i].state = State::done; }

    std::optional<std::uint32_t> serial(std::size_t i) const { return messages_[i].serial; }

private:
    enum class State : std::uint8_t { waits, runs, done };

    struct Message {
        std::optional<std::uint32_t> serial;
        Shared shared;
        bool ahead;
        State state;
    };

    bool may_start(std::size_t i) const {
        const Message& m = messages_[i];
        return std::none_of(messages_.begin(), messages_.begin() + static_cast<std::ptrdiff_t>(i),
                            [&](const Message& before) {
                                const bool unfinished = before.state != State::done;
                                return (before.ahead && unfinished) ||
                                       (m.shared == Shared::reads &&
                                        before.shared == Shared::writes && unfinished) ||
                                       (m.serial && before.serial == m.serial &&
                                        before.state == State::waits);
                            });
    }

    std::vector<Message> messages_;
};

TEST(EngineMessageOrder, AnySequenceStartsWhatTheRulesAllowAndAllOfItInTheEnd) {
    std::mt19937 random(20261223); // one run of it is as good as another: the same each time
    const auto one_in = [&](std::uint32_t n) { return random() % n == 0; };
    for (int run = 0; run < 3000; ++run) {
        Order order;
        Model model;
        std::map<std::size_t, Order::Ticket> running;
        std::size_t sent = 0;
        std::size_t finished = 0;
        const std::size_t messages = 1 + random() % 40;
        const auto look = [&] {
            std::map<std::optional<std::uint32_t>, std::vector<std::size_t>> by_serial;
            std::vector<std::size_t> started;
            while (auto next = order.next()) {
                const auto i = static_cast<std::size_t>(std::stoul(next->queue));
                running.emplace(i, next->ticket);
                started.push_back(i);
                by_serial[next->serial].push_back(i);
            }
            std::ranges::sort(started);
            ASSERT_EQ(started, model.start()) << "run " << run;
            for (const auto& [serial, in_order] : by_serial) {
                if (serial) { // the pool runs them as it is given them
                    ASSERT_TRUE(std::ranges::is_sorted(in_order)) << "run " << run;
                }
            }
        };
        while (finished < messages) {
            if (sent < messages && (running.empty() || one_in(2))) {
                const bool ahead = one_in(8);
                const auto shared = ahead       ? Shared::untouched
                                    : one_in(3) ? Shared::writes
                                    : one_in(2) ? Shared::reads
                                                : Shared::untouched;
                const auto serial = ahead || (shared != Shared::writes && one_in(3))
                                        ? std::nullopt
                                        : std::optional<std::uint32_t>(random() % 3);
                order.add(job(std::to_string(sent++), serial, shared, ahead));
                model.add(serial, shared, ahead);
            } else {
                ASSERT_FALSE(running.empty()) << "run " << run << ": what is left waits for ever";
                auto at = running.begin();
                std::advance(at, static_cast<std::ptrdiff_t>(random() % running.size()));
                order.done(at->second);
                model.done(at->first);
                running.erase(at);
                ++finished;
            }
            ASSERT_NO_FATAL_FAILURE(look());
        }
    }
}

} // namespace
