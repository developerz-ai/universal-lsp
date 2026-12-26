// What the shim passes on, and what it does when the daemon goes: no process, no socket. The
// same over real streams is pump_test.cpp, with real daemons session_survival_test.cpp.
#include "daemon/relay.hpp"
#include "engine/core/error.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/rpc/json.hpp"
#include "engine/transport/framing.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp;
using daemon::Relay;

const std::string initialize =
    R"({"jsonrpc":"2.0","id":0,"method":"initialize","params":{"protocolVersion":"2025-06-18",)"
    R"("capabilities":{"x":1},"clientInfo":{"name":"é😀"}}})"
    "\n";
const std::string initialized = R"({"jsonrpc":"2.0","method":"notifications/initialized"})"
                                "\n";

std::string welcome(const std::string& id, const std::string& version = "2025-06-18") {
    return R"({"jsonrpc":"2.0","id":)" + id + R"(,"result":{"protocolVersion":")" + version +
           R"("}})" + "\n";
}

std::string call(const std::string& id, const std::string& tool,
                 const std::string& arguments = "{}") {
    return R"({"jsonrpc":"2.0","id":)" + id + R"(,"method":"tools/call","params":{"name":")" +
           tool + R"(","arguments":)" + arguments + "}}\n";
}

std::string answer(const std::string& id, const std::string& text = "ok") {
    return R"({"jsonrpc":"2.0","id":)" + id + R"(,"result":{"content":[{"text":")" + text +
           R"("}]}})" + "\n";
}

/// A session's relay, and all that comes out of it.
struct Session {
    explicit Session(rpc::Protocol protocol = rpc::Protocol::mcp) : relay(protocol) {}

    /// As the daemon would read it.
    std::string to_daemon() {
        std::string all;
        for (auto next = relay.for_daemon(); !next.empty(); next = relay.for_daemon()) {
            all += next;
            relay.sent();
        }
        return all;
    }

    std::string client_says(std::string_view bytes) {
        relay.from_client(bytes);
        return to_daemon();
    }

    /// In reads of at most `chunk` bytes; as the client would read it.
    std::string daemon_says(std::string_view bytes, std::size_t chunk = std::string::npos) {
        std::string all;
        while (!bytes.empty()) {
            const auto room = relay.room();
            const std::size_t count = std::min({room.size(), chunk, bytes.size()});
            std::copy_n(bytes.begin(), count, room.begin());
            bytes.remove_prefix(count);
            all += relay.from_daemon(count);
        }
        return all;
    }

    /// Past the handshake.
    void begin() {
        EXPECT_EQ(client_says(initialize), initialize);
        EXPECT_EQ(daemon_says(welcome("0")), welcome("0"));
        EXPECT_EQ(client_says(initialized), initialized);
    }

    /// The daemon goes and another comes; what that one reads.
    std::string another_daemon() {
        told = relay.lost();
        relay.resumed();
        return to_daemon();
    }

    Relay relay;
    std::string told; // by `lost`
};

/// The id the relay's own `initialize` has in `replay`, as JSON.
std::string resume_id(const std::string& replay) {
    const auto doc = rpc::JsonDoc::parse(std::string_view(replay).substr(0, replay.find('\n')));
    EXPECT_EQ(doc.root().require("method").as_string(), "initialize") << replay;
    return "\"" + std::string(doc.root().require("id").as_string()) + "\"";
}

/// `text` without its first two lines: the handshake.
std::string past_handshake(const std::string& text) {
    const auto first = text.find('\n');
    const auto second = text.find('\n', first + 1);
    EXPECT_EQ(text.substr(first + 1, second - first), initialized) << text;
    return second == std::string::npos ? "" : text.substr(second + 1);
}

/// The text of the tool error `line` answers `id` with; "" and a failure when it is none.
std::string tool_error(const std::string& line, const std::string& id) {
    if (line.empty() || line.back() != '\n' || line.find('\n') != line.size() - 1) {
        ADD_FAILURE() << "not one line: '" << line << "'";
        return {};
    }
    EXPECT_NE(line.find("\"id\":" + id + ","), std::string::npos) << line;
    const auto doc = rpc::JsonDoc::parse(line);
    const auto result = doc.root().require("result");
    EXPECT_TRUE(result.require("isError").as_bool()) << line;
    const auto content = result.require("content").elements();
    return std::string(content.at(0).require("text").as_string());
}

TEST(Relay, PassesWholeMessagesBothWays) {
    Session s;
    s.begin();
    const std::string ask = call("1", "search");
    EXPECT_EQ(s.client_says(std::string_view(ask).substr(0, 20)), "") << "half a request";
    EXPECT_EQ(s.client_says(std::string_view(ask).substr(20)), ask);

    const std::string got = answer("1");
    EXPECT_EQ(s.daemon_says(std::string_view(got).substr(0, 30)), "") << "half an answer";
    EXPECT_EQ(s.daemon_says(std::string_view(got).substr(30)), got);
    EXPECT_FALSE(s.relay.needs_daemon()) << "nothing is owed";

    const std::string more = call("2", "search") + call("3", "map");
    EXPECT_EQ(s.client_says(more), more);
    const std::string note = R"({"jsonrpc":"2.0","method":"notifications/progress","params":{}})"
                             "\n";
    const std::string both = answer("3") + note + answer("2");
    EXPECT_EQ(s.daemon_says(both), both) << "at once, in the daemon's order";
    EXPECT_FALSE(s.relay.needs_daemon());
}

TEST(Relay, ReadsAsMuchFromSingleBytes) {
    Session s;
    s.begin();
    const std::string ask = call("1", "explore", R"({"query":"é😀 \"id\":9"})");
    std::string got;
    for (const char byte : ask) {
        got += s.client_says(std::string(1, byte));
    }
    EXPECT_EQ(got, ask);
    EXPECT_EQ(s.daemon_says(answer("1", "é😀"), 1), answer("1", "é😀"));
    EXPECT_FALSE(s.relay.needs_daemon());
    EXPECT_EQ(s.daemon_says(daemon::encode_ending(3), 1), "");
    EXPECT_EQ(s.relay.exit_code(), 3);
}

TEST(Relay, BeginsTheSessionAgainAndTheClientHearsNothingOfIt) {
    Session s;
    s.begin();
    EXPECT_FALSE(s.relay.lost().size());
    EXPECT_FALSE(s.relay.needs_daemon()) << "nobody asks anything: no daemon is started";
    s.relay.from_client(call("1", "search"));
    EXPECT_TRUE(s.relay.needs_daemon());
    s.relay.resumed();
    const std::string said = s.to_daemon();
    EXPECT_EQ(past_handshake(said), call("1", "search"));
    const auto replay = rpc::JsonDoc::parse(std::string_view(said).substr(0, said.find('\n')));
    const auto params = replay.root().require("params");
    EXPECT_EQ(params.require("protocolVersion").as_string(), "2025-06-18");
    EXPECT_EQ(params.require("clientInfo").require("name").as_string(), "é😀");

    EXPECT_EQ(s.daemon_says(welcome(resume_id(said)) + answer("1")), answer("1"));
    EXPECT_FALSE(s.relay.needs_daemon());
}

TEST(Relay, DropsTheHalfAnswerOfADaemonThatDied) {
    Session s;
    s.begin();
    s.client_says(call("1", "search") + call("2", "map"));
    const std::string whole = answer("1");
    const std::string half = answer("2", "from the first").substr(0, 45);
    EXPECT_EQ(s.daemon_says(whole + half), whole) << "the first is not held back for the second";
    const std::string said = s.another_daemon();
    EXPECT_EQ(s.told, "");
    EXPECT_EQ(past_handshake(said), call("2", "map")) << "what was answered is not asked again";
    EXPECT_EQ(s.daemon_says(welcome(resume_id(said)) + answer("2")), answer("2"));
}

TEST(Relay, AHalfSentRequestReachesTheNextDaemonWhole) {
    Session s;
    s.begin();
    const std::string ask = call("1", "search");
    s.relay.from_client(std::string_view(ask).substr(0, 25));
    EXPECT_EQ(past_handshake(s.another_daemon()), "");
    EXPECT_EQ(s.client_says(std::string_view(ask).substr(25)), ask);
}

TEST(Relay, AnUnansweredInitializeIsTheClientsOwnAgain) {
    Session s;
    EXPECT_EQ(s.client_says(initialize), initialize);
    EXPECT_EQ(s.another_daemon(), initialize) << "and no second one of the relay's";
    EXPECT_EQ(s.daemon_says(welcome("0")), welcome("0"));

    Session before; // a client that has said nothing yet
    EXPECT_EQ(before.relay.lost(), "");
    EXPECT_FALSE(before.relay.needs_daemon());
    before.relay.from_client(initialize);
    before.relay.resumed();
    EXPECT_EQ(before.to_daemon(), initialize);

    Session at_once; // one that does not wait for the answer
    at_once.client_says(initialize + initialized + call("1", "map"));
    EXPECT_EQ(at_once.another_daemon(), initialize + initialized + call("1", "map"));
}

TEST(Relay, SaysInitializedOnlyWhenTheClientHas) {
    Session s;
    s.client_says(initialize);
    s.daemon_says(welcome("0"));
    const std::string replay = s.another_daemon();
    EXPECT_EQ(std::ranges::count(replay, '\n'), 1) << replay;
    EXPECT_EQ(s.client_says(initialized), initialized);
}

TEST(Relay, NeverRepeatsACallThatMayHaveWritten) {
    for (const std::string tool : {"edit_symbol", "rename"}) {
        Session s;
        s.begin();
        s.client_says(call("1", "search") + call("\"w\"", tool, R"({"apply":true})") +
                      call("2", tool, R"({"apply":false})") + call("3", tool));
        const std::string said = s.another_daemon();
        EXPECT_EQ(past_handshake(said),
                  call("1", "search") + call("2", tool, R"({"apply":false})") + call("3", tool))
            << "previews only read";
        const std::string text = tool_error(s.told, "\"w\"");
        EXPECT_TRUE(text.starts_with("status: error\n")) << text;
        EXPECT_NE(text.find("`" + tool + "`"), std::string::npos) << text;
        EXPECT_NE(text.find("may"), std::string::npos) << text;
        EXPECT_NE(text.find("git diff"), std::string::npos) << text;
    }
    // A shape the tool refuses, or a tool of a later version: rather asked about than repeated.
    Session s;
    s.begin();
    s.client_says(call("1", "later", R"({"apply":"yes"})"));
    EXPECT_EQ(past_handshake(s.another_daemon()), "");
    EXPECT_NE(tool_error(s.told, "1"), "");
}

TEST(Relay, AWriteTheDaemonNeverHadWholeIsSentToTheNext) {
    Session s;
    s.begin();
    const std::string edit = call("1", "edit_symbol", R"({"apply":true})");
    s.relay.from_client(edit);
    EXPECT_EQ(s.relay.for_daemon(), edit); // and the write of it failed
    EXPECT_EQ(past_handshake(s.another_daemon()), edit) << "it cannot have happened";
    EXPECT_EQ(s.told, "");
    EXPECT_EQ(past_handshake(s.another_daemon()), "");
    EXPECT_NE(tool_error(s.told, "1"), "") << "now it can";
}

TEST(Relay, SendsARequestAgainOnce) {
    Session s;
    s.begin();
    const std::string list = R"({"jsonrpc":"2.0","id":8,"method":"tools/list"})"
                             "\n";
    s.client_says(call("7", "explore") + list);
    EXPECT_EQ(past_handshake(s.another_daemon()), call("7", "explore") + list);
    EXPECT_EQ(s.told, "");
    EXPECT_EQ(past_handshake(s.another_daemon()), "") << "it ended two: not a third";
    const auto eol = s.told.find('\n') + 1;
    const std::string text = tool_error(s.told.substr(0, eol), "7");
    EXPECT_NE(text.find("ulsp report"), std::string::npos) << text;
    const auto error = rpc::JsonDoc::parse(s.told.substr(eol));
    EXPECT_EQ(error.root().require("id").as_int(), 8);
    EXPECT_TRUE(error.root().require("error").is_object()) << "no tool: an error of the protocol";
    EXPECT_FALSE(s.relay.needs_daemon());
    EXPECT_EQ(s.client_says(call("9", "map")), call("9", "map")) << "and the session goes on";
}

// One that dies as it opens the session, or on its `initialize`, never comes to the request.
TEST(Relay, DaemonsThatTakeNoRequestAreNotTriedForEver) {
    Session s;
    s.begin();
    s.relay.from_client(call("1", "edit_symbol", R"({"apply":true})"));
    int daemons = 0;
    while (s.relay.needs_daemon()) {
        ASSERT_LT(++daemons, 20);
        s.told = s.relay.lost();
        if (s.told.empty()) {
            s.relay.resumed();
        }
    }
    EXPECT_NE(tool_error(s.told, "1"), "");
}

TEST(Relay, NobodyWaitsForWhatWasCancelled) {
    Session s;
    s.begin();
    const std::string cancel =
        R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":1}})"
        "\n";
    const std::string asked = call("1", "search") + call("\"1\"", "map");
    EXPECT_EQ(s.client_says(asked + cancel), asked + cancel);
    EXPECT_EQ(past_handshake(s.another_daemon()), call("\"1\"", "map")) << "1 is not \"1\"";
    // While there is no daemon, there is nothing to cancel there either.
    EXPECT_NE(s.relay.lost(), "");
    s.relay.from_client(call("2", "search"));
    s.relay.from_client(
        R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":2}})"
        "\n");
    EXPECT_FALSE(s.relay.needs_daemon());
}

TEST(Relay, ABatchIsOneMessage) {
    const std::string one = R"({"jsonrpc":"2.0","id":1,"method":"ping"})";
    const auto edit = [](bool apply) {
        return std::string(R"({"jsonrpc":"2.0","id":"b","method":"tools/call","params":{"name":)") +
               R"("rename","arguments":{"apply":)" + (apply ? "true" : "false") + "}}}";
    };
    Session s;
    s.begin();
    const std::string reads = "[" + one + "," + edit(false) + "]\n";
    s.client_says(reads);
    EXPECT_EQ(past_handshake(s.another_daemon()), reads);
    const std::string answers =
        R"([{"jsonrpc":"2.0","id":"b","result":{}},{"jsonrpc":"2.0","id":1,"result":{}}])"
        "\n";
    EXPECT_EQ(s.daemon_says(answers), answers);
    EXPECT_FALSE(s.relay.needs_daemon());

    s.client_says("[" + one + "," + edit(true) + "]\n");
    EXPECT_EQ(past_handshake(s.another_daemon()), "");
    const auto told = rpc::JsonDoc::parse(s.told).root().elements();
    ASSERT_EQ(told.size(), 2U) << s.told;
    EXPECT_TRUE(told[0].require("error").is_object());
    EXPECT_TRUE(told[1].require("result").require("isError").as_bool());
}

// The daemon answers it once, by no id. Waited for by its ids, it went to every daemon after that
// one, and an idle session started each.
TEST(Relay, ABatchTheDaemonRefusesIsNotWaitedFor) {
    Session s;
    s.begin();
    s.client_says(call("7", "search"));
    std::string batch = R"([{"jsonrpc":"2.0","method":"notifications/cancelled",)"
                        R"("params":{"requestId":7}})";
    for (std::size_t id = 100; id < 100 + rpc::max_batch; ++id) {
        batch += R"(,{"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"method":"ping"})";
    }
    EXPECT_EQ(s.client_says(batch + "]\n"), batch + "]\n");
    EXPECT_EQ(past_handshake(s.another_daemon()), call("7", "search")) << "nor is 7 cancelled";
    s.daemon_says(answer("7"));
    EXPECT_FALSE(s.relay.needs_daemon());
}

TEST(Relay, KnowsAnAnswerWhereverItsIdStands) {
    Session s;
    s.begin();
    const std::vector<std::string> answers = {
        R"({"result":{"id":5,"x":["]}",{"id":6}],"y":"\"id\":7,\\"},"jsonrpc":"2.0","id":1})",
        R"( { "jsonrpc" : "2.0" , "id" : 1 , "error" : { "code" : -1 , "message" : "m" } } )",
        R"({"id":1,"result":null})",
    };
    for (const std::string& line : answers) {
        s.client_says(call("1", "search"));
        EXPECT_EQ(s.daemon_says(line + "\n"), line + "\n");
        EXPECT_FALSE(s.relay.needs_daemon()) << line;
    }
    const std::vector<std::string> others = {
        R"({"jsonrpc":"2.0","id":2,"result":{"id":1}})",
        R"({"jsonrpc":"2.0","id":"1","result":{}})",
        R"({"jsonrpc":"2.0","id":1,"method":"roots/list"})",
        R"({"jsonrpc":"2.0","method":"notifications/message","params":{"id":1,"result":2}})",
        R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"m"}})",
        R"({"jsonrpc":"2.0","id":1)",
        "[]",
        "",
        "no JSON",
    };
    s.client_says(call("1", "search"));
    for (const std::string& line : others) {
        EXPECT_EQ(s.daemon_says(line + "\n"), line + "\n") << "it is the daemon's to say";
        EXPECT_TRUE(s.relay.needs_daemon()) << line;
    }
}

TEST(Relay, WhatIsNoRequestIsTheDaemonsToRefuse) {
    Session s;
    s.begin();
    for (const std::string line : {"no JSON\n", "7\n",
                                   R"({"jsonrpc":"2.0","id":1.5,"method":"x"})"
                                   "\n"}) {
        EXPECT_EQ(s.client_says(line), line);
        EXPECT_FALSE(s.relay.needs_daemon()) << "nobody waits for its answer by a name";
        EXPECT_EQ(s.relay.lost(), "");
        s.relay.from_client(line);
        EXPECT_TRUE(s.relay.needs_daemon());
        s.relay.resumed();
        EXPECT_EQ(past_handshake(s.to_daemon()), line);
    }
    EXPECT_EQ(s.client_says("\n \r\n"), "") << "a blank line is no message";
}

// The daemon ends the session over such a line (transport::FrameDecoder), as it does without a
// shim before it: the relay does not collect it for ever.
TEST(Relay, ALineOverTheCapGoesToTheDaemonAsItIs) {
    Session s;
    s.begin();
    const std::string chunk(std::size_t{1} << 20U, 'x');
    std::size_t sent = 0;
    std::size_t said = 0;
    while (sent == 0 && said <= 2 * transport::FrameDecoder::default_max_frame_bytes) {
        sent = s.client_says(chunk).size();
        said += chunk.size();
    }
    EXPECT_GT(sent, transport::FrameDecoder::default_max_frame_bytes);
}

TEST(Relay, ADaemonThatSpeaksOtherwiseCannotGoOn) {
    Session s;
    s.begin();
    s.client_says(call("1", "search"));
    const std::string id = resume_id(s.another_daemon());
    try {
        s.daemon_says(welcome(id, "2099-01-01"));
        ADD_FAILURE() << "the client goes by 2025-06-18";
    } catch (const core::IoError& e) {
        EXPECT_NE(e.problem().find("2099-01-01"), std::string::npos) << e.what();
        EXPECT_NE(tool_error(s.relay.give_up(e), "1").find(e.problem()), std::string::npos);
    }
    EXPECT_FALSE(s.relay.needs_daemon());

    Session refused;
    refused.begin();
    refused.client_says(call("1", "search"));
    const std::string again = resume_id(refused.another_daemon());
    EXPECT_THROW(refused.daemon_says(R"({"jsonrpc":"2.0","id":)" + again +
                                     R"(,"error":{"code":-32600,"message":"no"}})" + "\n"),
                 core::IoError);
}

TEST(Relay, TheEndOfTheInputWaitsForWhatIsOwed) {
    Session s;
    s.begin();
    s.relay.from_client(call("1", "search") + "half");
    s.relay.client_ended();
    EXPECT_FALSE(s.relay.nothing_more()) << "the daemon has not got it all";
    EXPECT_EQ(s.to_daemon(), call("1", "search")) << "what has no end is no message";
    EXPECT_TRUE(s.relay.nothing_more());
    EXPECT_TRUE(s.relay.needs_daemon());
    EXPECT_EQ(past_handshake(s.another_daemon()), call("1", "search"));
    EXPECT_TRUE(s.relay.nothing_more()) << "and the next one is told so, too";
    s.daemon_says(answer("1"));
    EXPECT_FALSE(s.relay.needs_daemon());
}

TEST(Relay, AHugeAnswerCostsWhatItIsLongAndIsNotKept) {
    Session s;
    s.begin();
    s.client_says(call("1", "export"));
    const std::string huge = answer("1", std::string(std::size_t{60} << 20U, 'x'));
    std::string got;
    std::string_view rest = huge;
    std::size_t given = 0;
    std::size_t moved = 0; // how often what has come was copied to a larger place
    const char* next = nullptr;
    while (!rest.empty()) {
        const auto room = s.relay.room();
        ASSERT_FALSE(room.empty());
        moved += room.data() == next ? 0U : 1U;
        const std::size_t count = std::min({room.size(), std::size_t{64} << 10U, rest.size()});
        std::copy_n(rest.begin(), count, room.begin());
        rest.remove_prefix(count);
        next = room.data() + count;
        const auto text = s.relay.from_daemon(count);
        given += text.empty() ? 0U : 1U;
        got += text;
    }
    EXPECT_TRUE(got == huge);
    EXPECT_EQ(given, 1U);
    EXPECT_LE(moved, 12U) << "doubled each time, not by the read";
    EXPECT_LE(s.relay.room().size(), std::size_t{1} << 20U) << "a session lasts for days";
}

TEST(Relay, AnEditorsBytesPassAsTheyCome) {
    Session s(rpc::Protocol::lsp);
    EXPECT_FALSE(s.relay.outlives_daemon());
    EXPECT_EQ(s.client_says("Content-Length: 40\r\n\r\n{\"js"), "Content-Length: 40\r\n\r\n{\"js");
    EXPECT_EQ(s.daemon_says("Content-Le"), "Content-Le");
    EXPECT_EQ(s.daemon_says("ngth: 2\r\n\r\n{}" + daemon::encode_ending(1)), "ngth: 2\r\n\r\n{}");
    EXPECT_EQ(s.relay.exit_code(), 1);
}

} // namespace
