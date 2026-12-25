// The daemon as a process when something goes wrong beside it: its editor leaves without a
// word, it dies under its session, the disk its log is on is full.
#include "daemon_fixture.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/lsp/uri.hpp"
#include "engine/rpc/json.hpp"

#include <filesystem>
#include <memory>
#include <string>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

class DaemonTrouble : public test::DaemonWorld {
protected:
    /// `ulsp serve --lsp` on `folder`, initialized.
    std::unique_ptr<test::Process> editor(const fs::path& folder, bool no_daemon = false) const {
        auto shim = no_daemon ? ulsp({"serve", "--lsp", "--no-daemon"}, home())
                              : ulsp({"serve", "--lsp"}, home());
        send(*shim, R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"capabilities":{},)"
                    R"("workspaceFolders":[{"name":"a","uri":")" +
                        lsp::path_to_uri(folder) + R"("}]}})");
        EXPECT_NE(answer(*shim, 1), "");
        send(*shim, R"({"jsonrpc":"2.0","method":"initialized","params":{}})");
        return shim;
    }

    static void send(test::Process& shim, const std::string& body) {
        shim.write("Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
    }

    /// The answer to the request `id`, past whatever else the server says; "" when none came.
    static std::string answer(test::Process& shim, int id) {
        while (const auto header = shim.read_until("\r\n\r\n", 30s)) {
            const auto size = std::stoul(header->substr(header->find(':') + 1));
            const std::string body = shim.read_bytes(size, 30s).value_or("{}");
            const auto doc = rpc::JsonDoc::parse(body);
            const auto got = doc.root().field("id");
            if (got.present() && !got.is_null() && got.as_int() == id) {
                return body;
            }
        }
        return "";
    }
};

// LSP 3.17, `exit`: 0 after a `shutdown`, else 1. The shim is the server the editor started.
TEST_F(DaemonTrouble, AnEditorGetsTheExitCodeItWouldWithoutADaemon) {
    test::make_chain_repo(repo("a"), "alpha", 2);
    for (const bool no_daemon : {true, false}) {
        const auto rude = editor(repo("a"), no_daemon);
        send(*rude, R"({"jsonrpc":"2.0","method":"exit"})");
        EXPECT_EQ(rude->wait(), 1) << no_daemon;

        const auto gone = editor(repo("a"), no_daemon);
        gone->close_input();
        EXPECT_EQ(gone->wait(), 1) << no_daemon;

        const auto polite = editor(repo("a"), no_daemon);
        send(*polite, R"({"jsonrpc":"2.0","id":2,"method":"shutdown"})");
        EXPECT_NE(answer(*polite, 2), "");
        send(*polite, R"({"jsonrpc":"2.0","method":"exit"})");
        EXPECT_EQ(polite->wait(), 0) << no_daemon;
    }
}

// A daemon dying under a session is no longer the client's failure: the shim
// reconnects and replays the handshake (docs/engine/daemon.md). The session
// stays live; only the client's own EOF ends it, with the ordinary exit code.
TEST_F(DaemonTrouble, ADaemonThatDiesUnderASessionKeepsTheSessionAlive) {
    test::make_chain_repo(repo("a"), "alpha", 2);
    const auto session = mcp(repo("a"));
    const auto pid = daemon_pid();
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(terminate(pid));
    ASSERT_TRUE(test::wait_until([&] { return !alive(pid); }));

    // No client re-initialize: the shim replayed it, and dropped its answer.
    // The bounded call fails if the shim exits instead of reconnecting; a
    // duplicate replayed initialize reply would break the request's id.
    const auto replied = session.client->call_raw(
        "tools/call", R"({"name":"status","arguments":{}})", std::nullopt, 5s);
    ASSERT_FALSE(replied.empty()) << "the shim did not reconnect"
                                  << why_running(*session.process, pid);
    const auto status = session.client->tool("status");
    EXPECT_EQ(field(status, "mode"), "daemon") << status;
    EXPECT_NE(field(status, "pid"), std::to_string(pid)) << status;
    const auto found = session.client->tool("search", R"({"query":"alphaFn1"})");
    EXPECT_NE(found.find("alphaFn1"), std::string::npos) << found;
    EXPECT_TRUE(session.process->running()) << why_running(*session.process);

    session.process->close_input();
    EXPECT_EQ(session.process->wait(), 0) << why_running(*session.process);
}

#if defined(__linux__)
// A full disk under the log: what could not be logged threw into whatever was at work, and
// where nothing may throw the daemon ended, with every session it had.
TEST_F(DaemonTrouble, AFullDiskCostsItsLogAndNothingElse) {
    const fs::path base = cache::cache_base({cache().string(), home().string(), cache().string()});
    cache::ensure_private_dir(base);
    fs::create_symlink("/dev/full", base / "daemon.log");
    test::make_chain_repo(repo("a"), "alpha", 5);

    const auto client = editor(repo("a"));
    // A notification that fails has only the log to say so, on a worker or before one has it.
    send(*client, R"({"jsonrpc":"2.0","method":"textDocument/didClose","params":)"
                  R"({"textDocument":{"uri":"untitled:never-opened"}}})");
    send(*client, R"({"jsonrpc":"2.0","method":"textDocument/didChange","params":{}})");
    send(*client,
         R"({"jsonrpc":"2.0","id":2,"method":"ulsp/settle","params":{"timeoutMs":20000}})");
    const std::string settled = answer(*client, 2);
    EXPECT_NE(settled.find(R"("settled":true)"), std::string::npos) << settled;

    // As many as the daemon tried: each start, load and failure above.
    const auto status = ulsp({"daemon", "status", "--json"}, home());
    const std::string json = status->read_line(10s).value_or("");
    EXPECT_EQ(status->wait(), 0);
    const auto doc = rpc::JsonDoc::parse(json);
    EXPECT_GT(doc.root().require("data").require("log_records_lost").as_int(), 0) << json;
    const auto text = ulsp({"daemon", "status"}, home());
    EXPECT_TRUE(text->read_until("\nlog_records_lost: ", 10s));
    (void)text->wait();

    const auto pid = daemon_pid();
    const auto stop = ulsp({"daemon", "stop"}, home());
    EXPECT_EQ(stop->wait(), 0);
    EXPECT_TRUE(test::wait_until([&] { return !alive(pid); }));
}
#endif

} // namespace
