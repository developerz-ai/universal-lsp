// `explore` asked about a file by its name: `hierarchy.cpp incomingCalls`. Where the answer is, is
// said; what is asked of the file may stand in a string, which no definition is called.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <regex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& r, std::string_view text) {
    return r.text.find(text) != std::string::npos;
}

/// The first group of every match, each once, in the order of the text.
std::vector<std::string> each(const std::string& text, const std::string& pattern) {
    const std::regex re(pattern);
    std::vector<std::string> out;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), re); it != std::sregex_iterator();
         ++it) {
        if (std::ranges::find(out, (*it)[1].str()) == out.end()) {
            out.push_back((*it)[1].str());
        }
    }
    return out;
}

/// The files whose source is shown.
std::vector<std::string> shown(const ToolCall& r) {
    return each(r.text, R"(\n\*\*`([^`]+)`\*\* — )");
}

/// The symbols the list of what was asked for names.
std::vector<std::string> listed(const ToolCall& r) {
    return each(r.text, R"(\n- `([^`]+)` \([^:)]+:\d+\) — )");
}

/// The files it names.
std::vector<std::string> listed_files(const ToolCall& r) {
    return each(r.text, R"(\n- `[^`]+` \(([^:)]+):\d+\) — )");
}

std::string first(const std::vector<std::string>& of) {
    return of.empty() ? "" : of.front();
}

class EngineMcpNamedFile : public ulsp::test::McpFixture {
protected:
    ToolCall explore(const std::string& query, const std::string& more = "") {
        return call("explore", R"({"query":")" + query + "\"" + more + "}");
    }

    /// What `snap` answers, whatever became of the files since.
    ulsp::render::Frame explore_of(std::shared_ptr<const ulsp::indexer::IndexSnapshot> snap,
                                   const std::string& query) {
        const ulsp::mcp::ToolEnv env{
            std::move(snap),
            repo(),
            ulsp::mcp::Deadline(harness_.clock, ulsp::mcp::default_deadline),
            nullptr,
            &session_->workspace(""),
            {}};
        ulsp::mcp::ExploreParams asked;
        asked.query = query;
        return ulsp::mcp::explore(env, asked);
    }

    /// A file whose functions are in a namespace, and one that is called like what is asked of it.
    void write_hierarchy() {
        spit(repo() / "server/hierarchy.cpp",
             "#include \"dispatcher.hpp\"\n\nnamespace shop::lsp {\n\n"
             "// The references of a file, all of them read.\n"
             "int uses_in(const File& file) {\n    int uses = 0;\n"
             "    for (const auto& reference : file.references) {\n        uses += reference.id;\n"
             "    }\n    return uses;\n}\n\n"
             "void register_hierarchy(Dispatcher& dispatcher) {\n"
             "    dispatcher.add(\"callHierarchy/incomingCalls\", 1);\n"
             "    dispatcher.add(\"callHierarchy/outgoingCalls\", 2);\n}\n\n}\n");
        spit(repo() / "scripts/callers.ts",
             "export function callersOf(file: string): string[] {\n  return [file];\n}\n\n"
             "export function readCallers(file: string): string[] {\n  return "
             "callersOf(file);\n}\n");
        spit(repo() / "scripts/calls.ts", "import { callersOf } from './callers';\n\n"
                                          "export function eachCaller(file: string): number {\n"
                                          "  return callersOf(file).length;\n}\n");
    }
};

// The question of a day's work: the file is known, the names in it are a protocol's.
TEST_F(EngineMcpNamedFile, WhatAskedOfAFileStandsInAStringThereLeadsToIt) {
    write_hierarchy();
    start();
    for (const std::string query :
         {"who reads all references of a file for each caller: hierarchy.cpp incomingCalls "
          "outgoingCalls",
          "hierarchy.cpp incomingCalls", "server/hierarchy.cpp callHierarchy/incomingCalls"}) {
        SCOPED_TRACE(query);
        const auto r = explore(query, R"(,"budget_chars":8000)");
        EXPECT_EQ(first(listed(r)), "shop::lsp::register_hierarchy") << r.text;
        EXPECT_EQ(first(shown(r)), "server/hierarchy.cpp") << r.text;
        EXPECT_TRUE(has(r, "\n15\t    dispatcher.add(\"callHierarchy/incomingCalls\", 1);"))
            << r.text;
        EXPECT_FALSE(has(r, "(scripts/callers.ts:")) << "a word of the question alone\n" << r.text;
        EXPECT_FALSE(has(r, "no exact match")) << r.text;
        EXPECT_TRUE(has(r, "incomingCalls\" (written at server/hierarchy.cpp:15)")) << r.text;
    }
}

// What the question says in words is looked for in that file too, comments and strings with it.
TEST_F(EngineMcpNamedFile, AQuestionAboutAFileIsAnsweredByItsText) {
    std::string server = "MAX_CLIENTS = 3\n\n\n";
    for (const std::string name : {"client_name", "client_age", "client_close", "client_limit"}) {
        server += "def " + name + "(client):\n    return client." + name + "\n\n\n";
    }
    spit(repo() / "app/server.py",
         server + "def accept(sock):\n    peer = sock.accept()\n    if peer.id > MAX_CLIENTS:\n"
                  "        peer.send('max number of clients reached')\n        return None\n"
                  "    return peer\n");
    spit(repo() / "app/limits.py", "def max_number_reached(clients):\n    return clients\n");
    start();
    const auto r = explore("what happens in server.py when the max number of clients is reached");
    EXPECT_EQ(first(listed(r)), "accept") << r.text;
    EXPECT_TRUE(has(r, "'max number of clients reached'")) << r.text;
}

// The first forty lines of a long function say nothing of what stands at its line 90.
TEST_F(EngineMcpNamedFile, ALongBodyIsShownAroundWhatIsAsked) {
    std::string body = "def replconf(client, argv):\n    \"\"\"Sets an option.\"\"\"\n";
    for (int i = 3; i < 120; ++i) {
        body += i == 90 ? "    if argv[1] == 'getack':  # answered at once\n"
                        : "    client.step(" + std::to_string(i) + ")\n";
    }
    spit(repo() / "app/replication.py", body + "    return client\n");
    start();
    for (const std::string query : {"what does replication.py do with GetAck_1 and getack",
                                    "replication.py replconf getack"}) {
        SCOPED_TRACE(query);
        const auto r = explore(query);
        EXPECT_TRUE(has(r, "\n1\tdef replconf(client, argv):\n")) << r.text;
        EXPECT_TRUE(has(r, "\n90\t    if argv[1] == 'getack':")) << r.text;
        EXPECT_TRUE(has(r, "\n94\t")) << "with some lines around it\n" << r.text;
        EXPECT_FALSE(has(r, "\n60\t")) << r.text;
        EXPECT_TRUE(has(r, "\n120\t    return client\n")) << r.text;
    }
    // Asked for by its name alone it begins at its start, as ever.
    EXPECT_TRUE(has(explore("replconf"), "\n40\t"));
}

// A path is asked for what is in the file. That is not the namespace all of it is in.
TEST_F(EngineMcpNamedFile, APathAloneIsAnsweredByWhatIsInTheFile) {
    write_hierarchy();
    start();
    const auto r = explore("server/hierarchy.cpp");
    EXPECT_EQ(listed_files(r), std::vector<std::string>{"server/hierarchy.cpp"}) << r.text;
    EXPECT_TRUE(has(r, "- `shop::lsp::uses_in` (server/hierarchy.cpp:6)")) << r.text;
    EXPECT_TRUE(has(r, "- `shop::lsp::register_hierarchy` (server/hierarchy.cpp:14)")) << r.text;
    EXPECT_FALSE(has(r, "- `shop` (")) << "a namespace is nobody's question\n" << r.text;
    EXPECT_TRUE(has(r, "\n6\tint uses_in(const File& file) {")) << r.text;
}

// A name beside a file that only uses it: the definition, and where the file has it.
TEST_F(EngineMcpNamedFile, ANameFromElsewhereIsShownWhereTheFileUsesIt) {
    spit(repo() / "lib/till.py", "def open_till():\n    return 1\n");
    spit(repo() / "lib/desk.py", "from lib.till import open_till\n\n\ndef shut():\n    return 2\n"
                                 "\n\ndef morning():\n    return open_till()\n");
    start();
    const auto r = explore("lib/desk.py open_till");
    EXPECT_EQ(listed(r), (std::vector<std::string>{"open_till", "morning"})) << r.text;
    EXPECT_EQ(shown(r), (std::vector<std::string>{"lib/till.py", "lib/desk.py"})) << r.text;
}

// The file was "not indexed", and what was offered instead was whatever is called `py`.
TEST_F(EngineMcpNamedFile, AFileWhereASymbolIsAskedForIsSaidToBeOne) {
    spit(repo() / "lib/till.py", "def open_till():\n    return 1\n");
    spit(repo() / "lib/desk.py",
         "from lib.till import open_till\n\n\ndef desk():\n    return open_till()\n");
    start();
    const auto impact = call("impact", R"({"handles":["lib/till.py"]})");
    EXPECT_TRUE(has(impact, "\n\"lib/till.py\" is a file: all of it is taken as changed\n"))
        << impact.text;
    EXPECT_TRUE(has(impact, "  1 calls  function desk (lib/desk.py:4) ")) << impact.text;
    EXPECT_FALSE(has(impact, "not indexed")) << impact.text;
    EXPECT_FALSE(has(impact, "names nothing")) << impact.text;

    struct Asked {
        std::string tool;
        std::string members;
    };

    for (const Asked& asked : std::vector<Asked>{
             {"symbol", R"("handle":"./lib/till.py")"},
             {"relations", R"("handle":"lib/till.py")"},
             {"relations", R"("handle":"lib/till.py","direction":"importers")"},
             {"path", R"("from":"lib/till.py","to":"desk")"},
             {"edit_symbol", R"("handle":"lib/till.py","op":"delete","apply":true)"}}) {
        SCOPED_TRACE(asked.tool + asked.members);
        const auto r = call(asked.tool, "{" + asked.members + "}");
        EXPECT_TRUE(r.text.starts_with("status: not_found\nsummary: lib/till.py is a file, and "
                                       "this is about a symbol\n"))
            << r.text;
        EXPECT_FALSE(has(r, "Nearest names")) << r.text;
        const auto next = r.next();
        ASSERT_FALSE(next.empty()) << r.text;
        const auto followed = call(next.front().tool, next.front().arguments);
        EXPECT_TRUE(has(followed, asked.members.find("importers") == std::string::npos
                                      ? "open_till"
                                      : "lib/desk.py"))
            << r.text << followed.text;
    }
}

// There is nothing to rank in a file that defines nothing, and nothing else was asked for.
TEST_F(EngineMcpNamedFile, AFileWithoutASymbolIsAnsweredForAlone) {
    spit(repo() / "lib/index.js", "export * from './till.js';\nexport * from './desk.js';\n");
    spit(repo() / "lib/till.js", "export function index() {\n  return 1;\n}\n");
    spit(repo() / "lib/desk.js", "export function lib() {\n  return 1;\n}\n");
    start();
    for (const std::string query : {"lib/index.js", "what does lib/index.js export"}) {
        SCOPED_TRACE(query);
        const auto r = explore(query);
        EXPECT_TRUE(has(r, "status: ok\nsummary: lib/index.js defines no symbol\n")) << r.text;
        EXPECT_TRUE(has(r, "\n1\texport * from './till.js';\n2\t")) << r.text;
        EXPECT_EQ(shown(r), std::vector<std::string>{"lib/index.js"}) << r.text;
    }
}

// What is asked of such a file is looked for in it all the same.
TEST_F(EngineMcpNamedFile, AFileWithoutASymbolSaysWhereItWritesWhatIsAsked) {
    spit(repo() / "lib/notes.py", std::string(80, '\n') + "# TILL_LIMIT is set by the desk\n");
    start();
    for (const std::string query :
         {"lib/notes.py TILL_LIMIT", "why does lib/notes.py say TILL_LIMIT"}) {
        const auto r = explore(query);
        EXPECT_TRUE(has(r, "summary: lib/notes.py defines no symbol; no symbol is called "
                           "\"TILL_LIMIT\" (written at lib/notes.py:81)\n"))
            << r.text;
    }
    const auto r = explore("lib/notes.py lib/gone.py DESK_LIMIT");
    EXPECT_TRUE(has(r, "summary: lib/notes.py defines no symbol; no exact match for "
                       "\"lib/gone.py\", \"DESK_LIMIT\"\n"))
        << r.text;
    EXPECT_TRUE(has(r, "\n`lib/gone.py` is not indexed: there is no such file.\n")) << r.text;
}

// Its first lines were the answer, as if they were all that it has.
TEST_F(EngineMcpNamedFile, AFileWithoutASymbolIsShownWhereItSaysWhatAQuestionAsks) {
    std::string text;
    for (int line = 1; line <= 100; ++line) {
        text += line == 80 ? "# Deploys are rolled back by the desk\n" : "# row\n";
    }
    spit(repo() / "lib/notes.py", text);
    start();
    const auto r = explore("how does lib/notes.py say that a deploy is rolled back");
    EXPECT_TRUE(has(r, "status: ok\nsummary: lib/notes.py defines no symbol\n")) << r.text;
    EXPECT_TRUE(has(r, "\n60\t# row\n... (gap) ...\n77\t# row\n")) << r.text;
    EXPECT_TRUE(has(r, "\n80\t# Deploys are rolled back by the desk\n")) << r.text;
    EXPECT_TRUE(has(r, "\n83\t# row\n```\nNot shown: lines 84-100\n")) << r.text;
    EXPECT_TRUE(has(explore("lib/notes.py"), "\nNot shown: lines 61-100\n"));
}

// Of more than eight files none was read, and what the last of them says nobody heard of.
TEST_F(EngineMcpNamedFile, ADirectoryWithoutASymbolIsShownWhereItSaysWhatAQuestionAsks) {
    for (const std::string name : {"a", "b", "c", "d", "e", "f", "g", "h", "i"}) {
        spit(repo() / ("notes/" + name + ".py"),
             name == "i" ? "# Deploys are rolled back by the desk\n" : "# row\n");
    }
    start();
    const std::string query = "how does notes/ say that a deploy is rolled back";
    const auto r = explore(query);
    EXPECT_TRUE(has(r, "\n1\t# Deploys are rolled back by the desk\n")) << r.text;
    const auto one = explore(query, R"(,"max_files":1)");
    EXPECT_EQ(shown(one), std::vector<std::string>{"notes/i.py"}) << one.text;
    EXPECT_TRUE(has(one, "\n+8 more files\n")) << one.text;
}

// Every file of a library opens its module, and none of its lines answers a question.
TEST_F(EngineMcpNamedFile, AModuleOfManyFilesIsNoAnswerWhereCodeIs) {
    for (const std::string name : {"View", "Text", "Mail", "Cable"}) {
        for (const std::string part : {"base", "log"}) {
            spit(repo() / ("lib/" + name + "_" + part + ".rb"),
                 "module Action" + name + "\n  class " + name + part +
                     "\n    def run\n      1\n    end\n  end\nend\n");
        }
    }
    spit(repo() / "lib/callbacks.rb", "class Callbacks\n  def skip_for(action)\n    only(action) "
                                      "|| except(action)\n  end\nend\n");
    start();
    const auto r = explore("how does before_action decide to skip an action: only except");
    EXPECT_EQ(first(listed(r)), "Callbacks::skip_for") << r.text;
    EXPECT_FALSE(has(r, "- `ActionView` (")) << "it has no source to show\n" << r.text;
    EXPECT_FALSE(has(r, "- `ActionMail` (")) << r.text;
}

// Two MiB of the files are read for one answer. What stands in the rest nobody looked for, and it
// read as if no file had it.
TEST_F(EngineMcpNamedFile, WhatWasNotReadForTheQuestionIsNamed) {
    std::string rest;
    while (rest.size() < (std::size_t{5} << 20) / 4) {
        rest += "# " + std::string(77, 'x') + "\n";
    }
    spit(repo() / "app/a.py", "def first():\n    return 1\n\n\n" + rest);
    spit(repo() / "app/b.py", "def second():\n    return 'needle_word'\n\n\n" + rest);
    start();
    for (const std::string query :
         {"app/a.py app/b.py needle_word", "where do app/a.py and app/b.py say needle_word"}) {
        const auto r = explore(query, R"(,"budget_chars":4000)");
        EXPECT_TRUE(has(r, "\nText not searched: `app/b.py` (the files before it are all that one "
                           "answer reads). What is asked may stand there.\n"))
            << r.text;
        const auto summary = r.text.substr(0, r.text.find("\nindex: "));
        EXPECT_NE(summary.find("; text not searched: app/b.py"), std::string::npos) << summary;
    }
    EXPECT_FALSE(has(explore("app/b.py needle_word"), "ext not searched")) << "alone it is";
}

// Of more than eight files none was read, and that a comment has it nobody said.
TEST_F(EngineMcpNamedFile, ADirectoryOfManyFilesIsSearchedForWhatNothingIsCalled) {
    std::string rest;
    while (rest.size() < (std::size_t{2} << 20)) {
        rest += "# " + std::string(77, 'x') + "\n";
    }
    for (int i = 0; i < 9; ++i) {
        const auto n = std::to_string(i);
        const std::string text = "\n\ndef open_" + n + "():\n    return " + n + "\n";
        spit(repo() / ("app/m" + n + ".py"), (i == 8 ? "# needle_word" : "") + text);
        spit(repo() / ("long/m" + n + ".py"), text + (i == 0 ? rest : ""));
    }
    start();
    for (const std::string query : {"app/ needle_word", "where does app/ say needle_word"}) {
        const auto r = explore(query);
        EXPECT_TRUE(has(r, "needle_word\" (written at app/m8.py:1)")) << r.text;
        EXPECT_FALSE(has(r, "no exact match")) << r.text;
    }
    EXPECT_TRUE(
        has(explore("long/ needle_word"),
            "\nText not searched: `long/m1.py` (the files before it are all that one answer "
            "reads), `long/m2.py`"));
}

// The lines of a file that was edited since are not those the index knows.
TEST_F(EngineMcpNamedFile, AFileThatChangedSinceIsNotSearchedAndNamed) {
    spit(repo() / "app/a.py", "def first():\n    return 'needle_word'\n");
    start();
    const auto before = session_->workspace("").latest(); // the watcher may be quick
    spit(repo() / "app/a.py", "def first():\n    return 1\n\n\nLAST = 'needle_word'\n");
    const auto f = explore_of(before, "app/a.py needle_word");
    EXPECT_NE(f.body.find("Text not searched: `app/a.py` (changed on disk since it was indexed)."),
              std::string::npos)
        << f.body;
    EXPECT_NE(f.summary.find("; text not searched: app/a.py"), std::string::npos) << f.summary;
}

// It had no symbol when it was indexed, and said so of the function it has since.
TEST_F(EngineMcpNamedFile, WhatAFileWithoutASymbolDefinesSinceItChangedIsNotKnown) {
    spit(repo() / "app/a.py", "# nothing yet\n");
    spit(repo() / "app/b.py", "# nor here\n");
    start();
    const auto before = session_->workspace("").latest();
    spit(repo() / "app/a.py", "def first():\n    return 1\n");
    const auto one = explore_of(before, "app/a.py");
    EXPECT_EQ(one.summary, "app/a.py changed on disk since it was indexed: what it defines now is "
                           "not known");
    EXPECT_EQ(one.body.find("no symbol"), std::string::npos) << one.body;
    EXPECT_NE(one.body.find("**`app/a.py`** — changed on disk since indexing; not shown"),
              std::string::npos)
        << one.body;
    EXPECT_EQ(explore_of(before, "app/a.py app/b.py").summary,
              "2 files: 1 defines no symbol, 1 changed on disk since it was indexed");
}

// Of a directory the first few files are shown, and read for that. What the others define now
// nobody has looked at.
TEST_F(EngineMcpNamedFile, OfTheFilesThatAreNotShownItIsSaidWhatTheIndexKnows) {
    for (const std::string name : {"a", "b", "c", "d", "e", "f"}) {
        spit(repo() / ("notes/" + name + ".py"), "# nothing yet\n");
    }
    start();
    const auto before = session_->workspace("").latest();
    spit(repo() / "notes/f.py", "def first():\n    return 1\n");
    const auto six = explore_of(before, "notes/");
    EXPECT_EQ(six.summary, "6 files: 4 define no symbol, 2 defined none when they were indexed");
    EXPECT_NE(six.body.find("\n+2 more files\n"), std::string::npos) << six.body;
    const auto five = explore_of(before, "notes/b.py notes/c.py notes/d.py notes/e.py notes/f.py");
    EXPECT_EQ(five.summary, "5 files: 4 define no symbol, 1 defined none when it was indexed");
    EXPECT_NE(five.body.find("\n+1 more file\n"), std::string::npos) << five.body;
}

// Its words are no names: `tools.py` is another file, and `my` nothing at all.
TEST_F(EngineMcpNamedFile, APathWithASpaceIsOnePath) {
    spit(repo() / "app/my tools.py",
         "def open_till():\n    return 1\n\n\ndef shut():\n    return 2\n");
    spit(repo() / "app/tools.py", "def tools():\n    return 1\n");
    start();
    for (const std::string query :
         {R"(\"app/my tools.py\")", "`app/my tools.py`", "'./app/my tools.py'", "app/my tools.py",
          R"(\"my tools.py\")", R"(what is in \"app/my tools.py\")", R"(\"app/my tools.py:5\")"}) {
        SCOPED_TRACE(query);
        const auto r = explore(query);
        EXPECT_EQ(shown(r), std::vector<std::string>{"app/my tools.py"}) << r.text;
        EXPECT_FALSE(has(r, "not indexed")) << r.text;
        EXPECT_FALSE(has(r, "no exact match")) << r.text;
    }
    for (const std::string query : {R"(\"app/my tools.py:shut\")", R"(\"app/my tools.py\" shut)"}) {
        const auto r = explore(query);
        EXPECT_EQ(first(listed(r)), "shut") << query << r.text;
    }
    // One that is asked for again leaves the others their place.
    std::string missing;
    for (const std::string name : {"one", "one", "one", "one", "two"}) {
        missing += R"(\"app/missing )" + name + R"(.py\" )";
    }
    const auto absent = explore(missing);
    EXPECT_TRUE(has(absent, "`app/missing one.py` is not indexed")) << absent.text;
    EXPECT_TRUE(has(absent, "`app/missing two.py` is not indexed")) << absent.text;
    // Two files, and a message with one in it, are no such path.
    EXPECT_TRUE(has(explore("app/tools.py app/none.py"), "`app/none.py` is not indexed"));
    EXPECT_FALSE(has(explore(R"(\"cannot read app/tools.py\")"), "not indexed"));
}

// Next.js groups its routes so. `/page.tsx` was "outside of the workspace".
TEST_F(EngineMcpNamedFile, APathWithABracketIsOnePath) {
    spit(repo() / "app/(shop)/page.tsx", "export function Till() {\n  return 1;\n}\n");
    spit(repo() / "app/[id]/page.tsx", "export function Desk() {\n  return 1;\n}\n");
    start();
    for (const std::string query :
         {R"(\"app/(shop)/page.tsx\")", "`app/(shop)/page.tsx`", "app/(shop)/page.tsx",
          R"(what is in \"app/(shop)/page.tsx\")", R"(\"app/(shop)/page.tsx:2\")"}) {
        SCOPED_TRACE(query);
        const auto r = explore(query);
        EXPECT_EQ(shown(r), std::vector<std::string>{"app/(shop)/page.tsx"}) << r.text;
        EXPECT_FALSE(has(r, "not indexed")) << r.text;
    }
    const auto r = explore("`app/[id]/page.tsx`");
    EXPECT_EQ(shown(r), std::vector<std::string>{"app/[id]/page.tsx"}) << r.text;
}

} // namespace
