// The daemon as a process when something goes wrong beside it: its editor leaves without a
// word, it dies under its session, it restarts, or the disk its log is on is full.
#include "daemon_fixture.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/lsp/uri.hpp"
#include "engine/rpc/json.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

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

// It has the editor's unsaved text: no other daemon could go on. An agent's session does
// (session_survival_test.cpp).
TEST_F(DaemonTrouble, ADaemonThatDiesUnderAnEditorIsAFailureOfTheServer) {
    test::make_chain_repo(repo("a"), "alpha", 2);
    const auto session = editor(repo("a"));
    const auto pid = daemon_pid();
    ASSERT_GT(pid, 0);
    ASSERT_TRUE(terminate(pid));
    EXPECT_EQ(session->wait(), 4);
}

using WorkFields = std::map<std::string, std::string>;

static std::vector<WorkFields> work_entries(const std::string& log, std::string_view marker) {
    constexpr std::string_view fallback_field = "; resolution_fallback=";
    std::istringstream lines(log);
    std::vector<WorkFields> entries;
    for (std::string line; std::getline(lines, line);) {
        const auto doc = rpc::JsonDoc::parse(line);
        const auto msg = doc.root().field("msg").as_string();
        const auto at = msg.find(marker);
        if (at == std::string_view::npos) {
            continue;
        }
        const auto fields = msg.substr(at + marker.size());
        std::istringstream tokens{std::string(fields.substr(0, fields.find(';')))};
        auto& entry = entries.emplace_back();
        for (std::string token; tokens >> token;) {
            if (const auto eq = token.find('='); eq != std::string::npos) {
                entry.emplace(token.substr(0, eq), token.substr(eq + 1));
            }
        }
        if (const auto fallback = fields.find(fallback_field); fallback != std::string_view::npos) {
            entry.emplace("resolution_fallback", fields.substr(fallback + fallback_field.size()));
        }
    }
    return entries;
}

TEST_F(DaemonTrouble, ARestartRestoresTheCacheAndOnlyResolvesTheEditedLeaf) {
    const auto root = repo("a");
    test::make_chain_repo(root, "alpha", 5);
    {
        const auto first = mcp(root);
        ASSERT_TRUE(test::settled(first.client->settle()));
        first.process->close_input();
        ASSERT_EQ(first.process->wait(), 0);
    }
    const auto pid = daemon_pid();
    ASSERT_GT(pid, 0);
    const auto stop = ulsp({"daemon", "stop"}, home());
    ASSERT_EQ(stop->wait(10s), 0);
    ASSERT_TRUE(test::wait_until([&] { return !alive(pid); }));

    const auto next = mcp(root);
    ASSERT_TRUE(test::settled(next.client->settle()));
    constexpr std::string_view marker = "index prepare: ";
    ASSERT_TRUE(test::wait_until([&] { return daemon_log().find(marker) != std::string::npos; }));
    const auto before = daemon_log();
    const auto preparations = work_entries(before, marker);
    ASSERT_FALSE(preparations.empty());
    auto prepared = preparations.back();
    EXPECT_EQ(prepared.erase("elapsed_ms"), 1U);
    const WorkFields expected_prepare{
        {"restored", "true"},
        {"materialized", "false"},
        {"files_resolved", "0"},
        {"files_republished", "0"},
    };
    EXPECT_EQ(prepared, expected_prepare);

    test::write_file(root / "src/d0/alpha_4.ts",
                     "import { alphaFn3 } from './alpha_3';\n"
                     "export function restoredLeaf() { return alphaFn3(1); }\n");
    ASSERT_TRUE(test::settled(next.client->settle()));
    const auto found = next.client->tool("search", R"({"query":"restoredLeaf"})");
    EXPECT_NE(found.find("src/d0/alpha_4.ts"), std::string::npos) << found;
    const auto old = next.client->tool("search", R"({"query":"alphaFn4"})");
    EXPECT_EQ(old.find("src/d0/alpha_4.ts"), std::string::npos) << old;
    ASSERT_TRUE(test::settled(next.client->settle())); // a no-op does not log work

    const auto log = daemon_log();
    ASSERT_TRUE(log.starts_with(before));
    const auto edits = work_entries(log.substr(before.size()), "index apply: ");
    ASSERT_EQ(edits.size(), 1U) << log;
    const WorkFields expected_edit{
        {"restored", "false"},       {"materialized", "false"},  {"files_resolved", "1"},
        {"resolutions_reused", "4"}, {"files_republished", "1"},
    };
    EXPECT_EQ(edits.front(), expected_edit);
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
