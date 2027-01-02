// docs/engine/cli-json.md is the schema of every `--json` answer, and here it is held
// against the real ones: each command that takes --json runs, and every field it answers
// has a row, every row a field. A renamed field therefore fails until the page says so,
// where a reviewer sees a row go.
#include "../cli/cli_fixture.hpp"
#include "../update/environment.hpp"
#include "daemon/status.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/crash/files.hpp"
#include "engine/daemon/service.hpp"
#include "engine/install/command.hpp"
#include "engine/install/plugin_command.hpp"
#include "engine/session/session.hpp"
#include "engine/update/auto_update.hpp"
#include "engine/update/command.hpp"
#include "engine/watch/null_watcher.hpp"
#include "json_page.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <set>

namespace ulsp::test {
namespace {

using cli::Exit;

class CliJson : public CliFixture {
protected:
    using Args = std::vector<std::string_view>;

    static std::string lines(const std::vector<std::string>& all) {
        std::string out;
        for (const auto& line : all) {
            out += "  " + line + "\n";
        }
        return out;
    }

    void hold(const std::string& command, const rpc::JsonValue& data, bool whole = true) {
        shown_.insert(command);
        const auto wrong = page_.disagreements(command, data, whole);
        EXPECT_TRUE(wrong.empty())
            << "`ulsp " << command << " --json` and docs/engine/cli-json.md disagree:\n"
            << lines(wrong)
            << "A field that is gone, renamed or of another type breaks what "
               "docs/engine/stability.md promises until the next major version. A new one "
               "needs only its row.";
    }

    /// Runs `args --json` and holds its `data` against the table of `command`.
    void answers(const std::string& command, Args args, Exit exit = Exit::ok,
                 const std::string& in = {}) {
        args.push_back("--json");
        const auto r = run(args, in);
        EXPECT_EQ(r.exit, exit) << command << ": " << r.out << r.err;
        const auto root = r.json().root();
        EXPECT_EQ(root.require("status").as_string(), cli::status_name(exit));
        EXPECT_TRUE(root.require("summary").is_string() && root.require("next").is_array());
        hold(command, root.require("data"));
    }

    /// Holds what a handler of a library above the command line fills in.
    template <class F>
    void fills(const std::string& command, F&& handler) {
        std::ostringstream progress;
        rpc::MutDoc doc;
        cli::Output out{progress, doc, doc.object()};
        static_cast<void>(handler(out));
        hold(command, rpc::JsonDoc::parse(doc.write(out.data)).root());
    }

    void index_commands();
    void question_commands();
    void check_commands();
    void data_commands();
    void setup_commands();
    void daemon_commands();

    JsonPage page_{ULSP_CLI_JSON_DOC};
    std::set<std::string> shown_;
};

void CliJson::index_commands() {
    const std::string snapshot = (scratch_.path() / "baseline").string();
    fs::create_directories(repo() / "node_modules");
    spit(repo() / "node_modules/lib.js", "x = 1\n");                         // `left_out`
    spit(repo() / "web/app.js", "let all='" + std::string(8000, 'x') + "'"); // `unparsed_files`
    answers("init", {"init"});
    answers("index", {"index", "--rebuild"});
    answers("index snapshot", {"index", "snapshot", snapshot});
    answers("status", {"status"});
    fs::remove(repo() / ".ulsp/index.json");
    const auto crashes = crash::crash_dir(cache::cache_base(cache_env()));
    ASSERT_FALSE(core::create_private_directories(crashes));
    spit(crashes / "crash-1000000001-5.txt", "ulsp crash 1\ntime: 2026-12-16T21:30:00Z\n"
                                             "signal: SIGSEGV (11)\nprocess: daemon\n");
    answers("status", {"status"}); // the marker's `problem`, and `crash`
    spit(repo() / "pkg/broken.py", "def broken(:\n    return 1\n");
    answers("status", {"status", "--strict"}, Exit::verdict_false); // `pending` files
    answers("sync", {"sync"});
    answers("settle", {"settle"});
    answers("doctor", {"doctor"});
    answers("changes", {"changes", "--since", snapshot});
}

void CliJson::question_commands() {
    answers("search", {"search", "parseConfig"});
    answers("symbol", {"symbol", "parseConfig"});
    answers("relations", {"relations", "src/config.ts:parseConfig"});
    // `_spare` has one use no edge records: 40 functions have the name, more than a
    // reference may have candidates (ADR 0010). A string spells `_asked`. `createStore` is
    // imported under another name.
    for (int i = 0; i < 40; ++i) {
        spit(repo() / ("many/m" + std::to_string(i) + ".py"), "def _spare():\n    return 1\n");
    }
    spit(repo() / "pkg/late.py", "def _asked():\n    return 1\n\n\n"
                                 "def late(plugin):\n    return plugin._spare(\"_asked\")\n");
    // `possible_tests`: one of the uses no edge records is a test's.
    spit(repo() / "tests/test_late.py", "def test_late(plugin):\n    assert plugin._spare()\n");
    spit(repo() / "tests/run.sh", "one() { echo 1; }\none\n");
    spit(repo() / "tests/run.unheard", "one\n");
    spit(repo() / "native/put.cpp", "int put(int a) { return a; }\n"
                                    "int put(int a, int b) { return put(a + b); }\n");
    spit(repo() / "web/store.js", "export default function createStore() {}\n");
    spit(repo() / "web/boot.js", "import make from './store';\nmake();\n");
    // `not_read`: a bundle, which is searched for the name and not parsed.
    spit(repo() / "web/app.js", "createStore();let all='" + std::string(8000, 'x') + "'");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    for (const std::string command : {"symbol", "relations", "impact"}) {
        answers(command, {command, "many/m1.py:_spare"});
        answers(command, {command, "_asked"});
        answers(command, {command, "createStore"});
        answers(command, {command, "Store.get"}); // `guesses`
    }
    answers("relations", {"relations", "native/put.cpp:put"}); // `overloads`
    // `elsewhere`: Java's name for a function of Kotlin.
    spit(repo() / "shop/Named.kt",
         "package shop\n@JvmName(\"other\")\nfun top(): Int { return 1 }\n");
    spit(repo() / "shop/By.java",
         "package shop;\nclass By {\n  int by() { return NamedKt.other(); }\n}\n");
    // `proven_by`: a call of any of the clauses. `imports`: a file that only hands a name on.
    spit(repo() / "lib/area.ex", "defmodule Area do\n  def of(0), do: 0\n  def of(n), do: n\nend\n"
                                 "defmodule Plot do\n  def go(n), do: Area.of(n)\nend\n");
    spit(repo() / "web/names.ts", "export function given() {}\n");
    spit(repo() / "web/index.ts", "export { given } from './names';\n");
    // `uncertain_lines`: a call of the name, beside the one that is proven.
    spit(repo() / "web/quay.ts", "export class Quay { moor() { return 1; } }\n"
                                 "export function quay(): Quay { return new Quay(); }\n");
    spit(repo() / "web/dock.ts", "import { quay } from './quay';\nimport { other } from 'lib';\n"
                                 "export function dock() {\n  quay().moor();\n"
                                 "  other().moor();\n}\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    answers("relations", {"relations", "Quay.moor"});
    answers("relations", {"relations", "Area.of"});
    answers("impact", {"impact", "Area.of"});
    answers("relations", {"relations", "given"});
    answers("impact", {"impact", "given"});
    answers("symbol", {"symbol", "given"});
    for (const std::string command : {"symbol", "relations", "impact"}) {
        answers(command, {command, "shop/Named.kt:top"});
    }
    // `places`, `read_as`, and `place_count`: a class of two files, and another package's.
    spit(repo() / "shop/Gemfile", "");
    spit(repo() / "shop/till.rb", "class Till\n  def self.open = 1\nend\n");
    spit(repo() / "shop/cash.rb", "class Till\n  def count = Till.open\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    for (const std::string command : {"symbol", "relations"}) {
        answers(command, {command, "Till"});
        answers(command, {command, "Till#open"});
    }
    answers("path", {"path", "Till", "Till#open"});
    answers("path", {"path", "Till.count", "Till", "--allow-heuristic"});
    spit(repo() / "bank/Gemfile", "");
    spit(repo() / "bank/till.rb", "class Till\n  def shut = 1\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    hold("relations", run({"relations", "Till", "--json"}).json().root().require("data"), false);
    const std::string diff = "diff --git a/src/config.ts b/src/config.ts\n"
                             "--- a/src/config.ts\n+++ b/src/config.ts\n"
                             "@@ -2,1 +2,1 @@\n-x\n+y\n"
                             "diff --git a/src/gone.ts b/src/gone.ts\n"
                             "--- a/src/gone.ts\n+++ b/src/gone.ts\n@@ -1,1 +1,1 @@\n-x\n+y\n";
    // src/gone.ts is not indexed, so what depends on it is not in the answer.
    spit(repo() / "tests/test_over_limit.py", std::string(9U << 10, '\n'));
    fs::resize_file(repo() / "tests/test_over_limit.py", (std::uintmax_t{64} << 20) + 1);
    answers("impact", {"impact", "--diff", "-"}, Exit::verdict_false, diff);
    // `tests_not_indexed`, and Bash, whose plugin does not say what a test is.
    answers("affected", {"affected", "tests/run.unheard", "--diff", "-"}, Exit::verdict_false,
            diff);
    for (const std::string command : {"impact", "affected"}) {
        const auto over = run({command, "--diff", "-", "--json"}, diff);
        EXPECT_EQ(over.exit, Exit::verdict_false) << over.out;
        const auto json = over.json();
        const auto paths = json.root().require("data").require("test_files_over_limit").elements();
        ASSERT_EQ(paths.size(), 1U) << over.out;
        EXPECT_EQ(paths.front().as_string(), "tests/test_over_limit.py");
    }
    fs::remove(repo() / "tests/test_over_limit.py");
    // `gone`: the diff renames what another file still calls.
    spit(repo() / "pkg/coin.py", "def flip():\n    return 1\n");
    spit(repo() / "pkg/purse.py", "from pkg.coin import toss\n\n\ndef pay():\n    toss()\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const std::string renames = "--- a/pkg/coin.py\n+++ b/pkg/coin.py\n@@ -1,2 +1,2 @@\n"
                                "-def toss():\n+def flip():\n     return 1\n";
    answers("impact", {"impact", "--diff", "-"}, Exit::ok, renames);
    answers("affected", {"affected", "--diff", "-"}, Exit::ok, renames);
    const std::string cut = renames.substr(0, renames.find("     return")); // `cut`
    answers("impact", {"impact", "--diff", "-"}, Exit::verdict_false, cut);
    answers("affected", {"affected", "--diff", "-"}, Exit::verdict_false, cut);
    const std::string padding(std::size_t{5} << 20, '\n');
    // A test that is too large to be indexed is one of them by a name anywhere in it.
    spit(repo() / "tests/test_large.py", padding + "flip()\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto large_test = run({"affected", "pkg/coin.py", "--json"}).json();
    const auto with_it = large_test.root().require("data");
    hold("affected", with_it);
    EXPECT_TRUE(std::ranges::any_of(with_it.require("paths").elements(), [](const auto& path) {
        return path.as_string() == "tests/test_large.py";
    }));
    EXPECT_TRUE(with_it.require("test_files_over_limit").elements().empty());
    fs::remove(repo() / "tests/test_large.py");
    // A skipped caller outside a test path still belongs to the broader `too_large` field.
    spit(repo() / "native/target.c", "int native_target(void) { return 1; }\n");
    spit(repo() / "native/caller.c", "int caller(void) { return native_target(); }\n" + padding);
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto oversized_use = run({"affected", "native/target.c", "--json"});
    EXPECT_EQ(oversized_use.exit, Exit::verdict_false) << oversized_use.out << oversized_use.err;
    const auto oversized_json = oversized_use.json();
    const auto oversized = oversized_json.root().require("data");
    hold("affected", oversized);
    const auto sources = oversized.require("too_large").elements();
    ASSERT_EQ(sources.size(), 1U) << oversized_use.out;
    EXPECT_EQ(sources.front().as_string(), "native/caller.c");
    EXPECT_TRUE(oversized.require("test_files_over_limit").elements().empty());
    fs::remove(repo() / "native/caller.c");
    answers("path", {"path", "src/main.ts:main", "defaults"});
    answers("path", {"path", "src/main.ts:main", "defaults", "--k", "3"});
    answers("path", {"path", "defaults", "src/main.ts:main"}, Exit::verdict_false);
    // A name that a test's helper has as well, and one that two of the program have.
    spit(repo() / "tests/fakes.py", "def open_store():\n    return None\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    for (const std::string command : {"symbol", "relations", "path"}) {
        Args args{command, "open_store"};
        Args several{command, "main"};
        if (command == "path") {
            args.insert(args.begin() + 1, "serve");
            several.push_back("serve");
        }
        answers(command, args);
        several.push_back("--json");
        const auto refused = run(several);
        ASSERT_EQ(refused.exit, Exit::usage) << refused.out;
        hold(command, refused.json().root().require("data"), false);
    }
    fs::remove(repo() / "tests/fakes.py");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    for (Args slip : {Args{"search", "sevre"}, // `nearest`
                      {"symbol", "open_stroe"},
                      {"relations", "open_stroe"},
                      {"impact", "open_stroe"},
                      {"path", "serve", "open_stroe"}}) {
        slip.push_back("--json");
        hold(std::string(slip.front()), run(slip).json().root().require("data"), false);
    }
    answers("explore", {"explore", "parseConfig"});
    answers("map", {"map"});
    answers("trace", {"trace"}, Exit::ok, "  File \"pkg/store.py\", line 7, in open_store\n");
}

void CliJson::check_commands() {
    const std::string rules = (scratch_.path() / "rules.toml").string();
    spit(rules, "[rule.no-parse]\nlang = \"typescript\"\npattern = \"parseConfig($X)\"\n");
    answers("sg", {"sg", "parseConfig($X)", "--lang", "typescript"});
    answers("sg", {"sg", "--rules", rules}, Exit::verdict_false);
    answers("sg", {"sg", "parseConfig($X)", "--lang", "typescript", "--rewrite",
                   "parseConfig($X, 1)", "--dry-run"});
    answers("sg",
            {"sg", "parseConfig($X)", "--lang", "typescript", "--rewrite", "parseConfig((",
             "--dry-run"},
            Exit::verdict_false); // `refused`
    answers("cycles", {"cycles"}, Exit::verdict_false);
    spit(repo() / "docs/drift.md", "`Store.vanished` is long gone.\n");
    spit(repo() / "ulsp.toml", "[layers.app]\npaths = [\"pkg/service.py\"]\nmay_use = []\n"
                               "[layers.store]\npaths = [\"pkg/store.py\"]\nmay_use = []\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    answers("check-docs", {"check-docs"}, Exit::verdict_false);
    answers("affected", {"affected", "docs/drift.md"}); // `documents`
    // `doubts[].guessed`: the program may ask any of the two whether it is open. The one that
    // changed has a base, for who has a class that stands alone wrote its name.
    spit(repo() / "gates/gate.py",
         "class Gate(Hatch):\n    def is_open(self):\n        return 1\n");
    spit(repo() / "gates/door.py", "class Door:\n    def is_open(self):\n        return 1\n");
    spit(repo() / "gates/run.py", "import sys\n\nif __name__ == \"__main__\":\n"
                                  "    sys.argv[0].is_open()\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    answers("affected", {"affected", "gates/gate.py"});
    answers("check-layers", {"check-layers"}, Exit::verdict_false);
    // `by_association`: an order has lines.
    spit(repo() / "desk/config/application.rb", "module Desk\n  class Application\n  end\nend\n");
    spit(repo() / "desk/app/models/order.rb",
         "class Order < ActiveRecord::Base\n  has_many :lines\nend\n");
    spit(repo() / "desk/app/models/line.rb", "class Line < ActiveRecord::Base\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    answers("affected", {"affected", "desk/app/models/line.rb"});
}

void CliJson::data_commands() {
    const auto file = [&](const char* name) { return (scratch_.path() / name).string(); };
    const std::string scip = file("graph.scip");
    answers("export", {"export", "--scip", scip});
    answers("export", {"export", "--sqlite", file("graph.db")});
    answers("import", {"import", "--scip", scip});
    constexpr char log[] = "\0aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n\n"
                           "src/config.ts\nsrc/main.ts\n";
    answers("ingest-cochange", {"ingest-cochange"}, Exit::ok, std::string(log, sizeof(log) - 1));
    const std::string store = slurp(repo() / "pkg/store.py");
    std::string blame;
    std::size_t number = 0;
    std::istringstream source(store);
    for (std::string line; std::getline(source, line);) {
        const std::string n = std::to_string(++number);
        blame += "3333333333333333333333333333333333333333 " + n + " " + n +
                 " 1\nauthor Ann\nauthor-time 1765152000\n\t" + line + "\n";
    }
    answers("ingest-blame", {"ingest-blame", "pkg/store.py"}, Exit::ok, blame);
    answers("ingest-profile", {"ingest-profile", "-"}, Exit::ok, "main;open_store 42\n");
    answers("symbol", {"symbol", "open_store"}); // its `history`
    answers("bench", {"bench", "--runs", "1"});
    answers("report", {"report", "--out", file("report.md")});
    answers("cache ls", {"cache", "ls"});
    answers("cache prune", {"cache", "prune", "--dry-run"});
    answers("help", {"help"});
}

void CliJson::setup_commands() {
    daemon::ServiceTarget units;
    units.keep_dir = scratch_.path() / "config";
    units.unit_dir = units.keep_dir / "systemd" / "user";
    units.executable = "/opt/ulsp";
    units.socket = scratch_.path() / "ulsp.sock";
    fills("service install", [&](auto& out) { return daemon::install_service(units, false, out); });
    fills("service status", [&](auto& out) { return daemon::service_status(units, out); });
    fills("service uninstall",
          [&](auto& out) { return daemon::uninstall_service(units, false, out); });

    // The user's own files, here in a home of their own; a dry run writes none.
    const std::string home = (scratch_.path() / "home").string();
    const std::string project = repo().string();
    const std::array<Variable, 4> mine{Variable{"HOME", home}, Variable{"USERPROFILE", home},
                                       Variable{"XDG_STATE_HOME", home},
                                       Variable{"LOCALAPPDATA", home}};
    for (const std::string verb : {"install", "uninstall"}) {
        for (const Args& target :
             {Args{"--client", "cursor"}, Args{"--project", "--root", project}}) {
            Args args{verb, "--dry-run"};
            args.insert(args.end(), target.begin(), target.end());
            const auto parsed = cli::parse(args);
            fills(verb, [&](auto& out) { return install::run_install(parsed, out); });
        }
    }

    install::PluginEnv env{repo(), scratch_.path() / "store", {}, {}};
    env.options.official_grammars.emplace_back("lua"); // what toy-lang borrows
    std::string lock = "version = 2\n";
    for (const std::string name : {"toy", "zig"}) {
        lock += "\n[plugin." + name + "]\ngit = \"https://example.com/o/" + name +
                "\"\nref = \"v1\"\ncommit = \"" + std::string(40, 'c') +
                "\"\ncontent = \"sha256:" + std::string(64, 'd') + "\"\n";
    }
    spit(repo() / "ulsp.lock", lock);
    const auto plugin = [&](const std::string& command, const Args& args) {
        const auto parsed = cli::parse(args);
        fills(command, [&](auto& out) { return install::run_plugin(parsed, env, out); });
    };
    plugin("plugin list", {"plugin", "list"});
    plugin("plugin remove", {"plugin", "remove", "toy"});
    plugin("plugin remove", {"plugin", "remove", "zig"}); // none left, for the next command
    plugin("plugin check", {"plugin", "check", ULSP_PLUGIN_FIXTURES "/toy-lang"});
    // One with a key a minor release may change.
    const fs::path provisional = scratch_.path() / "provisional";
    fs::create_directories(provisional);
    spit(provisional / "plugin.lua",
         "return { name = 'maybe', version = '1.0.0', engine = '>=1.0',\n"
         "  languages = { { id = 'maybe', extensions = { '.maybe' } } },\n"
         "  grammar = { official = 'lua' }, queries = { highlights = '(identifier) @variable' },\n"
         "  receivers = { constructions = {} } }\n");
    const std::string checked = provisional.string();
    plugin("plugin check", {"plugin", "check", checked});

    const update::Version from{1, 0, 0, {}};
    fills("update", [&](auto& out) {
        return update::update_answer(
            {update::UpdateOutcome::Kind::available, from, update::Version{1, 1, 0, {}}},
            "/opt/ulsp", update::Manager::none, out);
    });
}

void CliJson::daemon_commands() {
    session::RegistryOptions options;
    options.host.clock = &clock_;
    options.host.cache_env = cache_env();
    options.host.watcher = [](const fs::path&) { return std::make_unique<watch::NullWatcher>(); };
    session::WorkspaceRegistry registry(std::move(options));
    const session::ProcessInfo process{"daemon", 1, clock_.now(), &clock_};
    session::Session session(registry, repo(), process);
    ASSERT_FALSE(session.workspace("").settle({}, std::chrono::minutes{1}).timed_out);
    const core::Logger log({}, clock_);
    fills("daemon status", [&](auto& out) {
        out.doc.set(out.data, "running", out.doc.boolean(true));
        out.doc.set(out.data, "socket", out.doc.string("/run/ulsp.sock"));
        daemon::detail::set_status(registry, process, log, out.doc, out.data);
        // `updates`, of a ulsp that updated itself, was then held, and saw a new major version.
        const auto updates = out.doc.object();
        out.doc.set(out.data, "updates", updates);
        const update::Version version{1, 0, 0, {}};
        update::Installed here;
        here.request.current = version;
        here.state = scratch_.path() / "state";
        static_cast<void>(update::change_state(*here.state, [&](update::UpdateState& s) {
                              s.last_check = update::WallTime{};
                              s.last_result = "nothing newer to install";
                              s.next_major = update::Version{2, 0, 0, {}};
                              s.last_update = {version, version, update::WallTime{}};
                          }).value());
        update::update_standing(here).fill(out.doc, updates);
        return 0;
    });
}

TEST_F(CliJson, EveryAnswerIsTheTableOfItsCommand) {
    index_commands();
    question_commands();
    check_commands();
    data_commands();
    setup_commands();
    daemon_commands();

    // What this process cannot show: the network's, a live daemon. Their suites hold the
    // same page: plugin_command_test, daemon_process_test.
    const std::set<std::string> shown_elsewhere{"plugin install", "plugin update", "daemon stats",
                                                "daemon stop"};
    for (const cli::Command& c : cli::commands()) {
        const std::string name = c.name();
        if (!c.takes("--json")) {
            EXPECT_FALSE(page_.documents(name)) << name << " has a section and no --json";
            continue;
        }
        EXPECT_TRUE(page_.documents(name))
            << "docs/engine/cli-json.md has no section `" << name << "`";
        EXPECT_NE(shown_.contains(name), shown_elsewhere.contains(name))
            << "run `" << name << " --json` here";
    }
    std::vector<std::string> unseen;
    for (const auto& field : page_.unseen()) {
        // An extraction that throws, a rewrite a file stops half way, and one after a call that
        // was killed: no fixture makes them happen (workspace_index_test and cli_rewrite_test
        // do). The client adds the daemon's `crash` (daemon_process_test). Two fields are
        // Linux's alone.
        const bool injected = field.ends_with("failures[]") || field == "sg: not_written" ||
                              field == "sg: restored" || field == "sg: put_back" ||
                              field == "daemon status: crash";
#if defined(__linux__)
        const bool of_linux = false;
#else
        const bool of_linux =
            field == "daemon status: anon_rss" || field == "daemon status: mapped_rss";
#endif
        if (!injected && !of_linux && !shown_elsewhere.contains(field.substr(0, field.find(':')))) {
            unseen.push_back(field);
        }
    }
    EXPECT_TRUE(unseen.empty()) << "documented, and in no answer:\n" << lines(unseen);
}

// A command that stops early answers the same envelope, with less in `data`.
TEST_F(CliJson, AFailureIsTheSameEnvelope) {
    for (const auto& [args, status] : std::vector<std::pair<Args, std::string_view>>{
             {{"search", "x", "--json"}, "unusable"},
             {{"search", "--json"}, "usage"},
             {{"serach", "--json"}, "usage"},
             {{"path", "nope", "nada", "--json"}, "unusable"}}) {
        const auto r = run(args);
        const auto root = r.json().root();
        EXPECT_EQ(root.require("status").as_string(), status) << r.out;
        EXPECT_FALSE(root.require("summary").as_string().empty());
        EXPECT_TRUE(root.require("data").is_object() && root.require("next").is_array());
    }
}

} // namespace
} // namespace ulsp::test
