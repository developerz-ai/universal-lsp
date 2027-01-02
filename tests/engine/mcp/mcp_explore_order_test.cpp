// In which order `explore` shows what it found, and what goes first when the answer is cut to
// a budget: the source of what was asked for is the last thing to go.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <regex>
#include <string>
#include <string_view>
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

/// The files the list of what was asked for names.
std::vector<std::string> listed(const ToolCall& r) {
    return each(r.text, R"(\n- `[^`]+` \(([^:)]+):\d+\) — )");
}

std::string first(const std::vector<std::string>& of) {
    return of.empty() ? "" : of.front();
}

class EngineMcpExploreOrder : public ulsp::test::McpFixture {
protected:
    ToolCall explore(const std::string& query, const std::string& more = "") {
        return call("explore", R"({"query":")" + query + "\"" + more + "}");
    }
};

// One exact name is worth more than any number of weak matches in another file.
TEST_F(EngineMcpExploreOrder, AFileRanksByItsBestMatchAndNotByHowManyItHas) {
    spit(repo() / "app/cart_total.py", "class CartTotal:\n    amount = 0\n");
    spit(repo() / "app/a_view.py", "class First:\n    cart = 1\n    total = 1\n\n\n"
                                   "class Second:\n    cart = 2\n    total = 2\n\n\n"
                                   "class Third:\n    cart = 3\n    total = 3\n");
    start();
    for (const std::string query : {"Cart Total", "cart total", "CartTotal cart total"}) {
        SCOPED_TRACE(query);
        const auto r = explore(query);
        EXPECT_EQ(first(shown(r)), "app/cart_total.py") << r.text;
        EXPECT_EQ(first(listed(r)), "app/cart_total.py") << r.text;
    }
    // Between files whose best is alike, the one with more of what was asked for.
    const auto r = explore("cart total amount");
    EXPECT_EQ(first(shown(r)), first(listed(r))) << r.text;
}

// Of the definitions one name has, `search` and `explore` lead with the same one.
TEST_F(EngineMcpExploreOrder, OneNameLeadsWithWhatSearchLeadsWith) {
    std::string uses = "from lib.ledger import Ledger\n\n\n";
    for (int i = 0; i < 12; ++i) {
        uses +=
            "def use_" + std::to_string(i) + "(ledger: Ledger):\n    return ledger.settle()\n\n\n";
    }
    spit(repo() / "lib/ledger.py", "class Ledger:\n    def settle(self):\n        return 1\n");
    spit(repo() / "lib/uses.py", uses);
    for (const std::string name : {"a", "b", "c", "d", "e", "f", "g", "h", "i"}) {
        // Each calls something of its own, which a walk from the name leaks into.
        spit(repo() / ("app/" + name + ".py"), "class " + name +
                                                   "Desk:\n    def settle(self):\n"
                                                   "        return 1\n");
        spit(repo() / ("tests/test_" + name + ".py"), "def settle():\n    return 2\n");
    }
    start();
    const auto r = explore("settle");
    EXPECT_TRUE(call("search", R"({"query":"settle"})").text.find("lib/ledger.py:2") <
                call("search", R"({"query":"settle"})").text.find("app/"));
    EXPECT_EQ(first(listed(r)), "lib/ledger.py") << r.text;
    EXPECT_EQ(first(shown(r)), "lib/ledger.py") << r.text;
    EXPECT_FALSE(has(r, "(tests/test_")) << "code first: there are more than are listed\n"
                                         << r.text;
}

// `lib/till.py open`: the one there. Others of the name are other things.
TEST_F(EngineMcpExploreOrder, ANameBesideAFileThatHasItIsTheOneThere) {
    spit(repo() / "lib/till.py", "class Till:\n    def open(self):\n        return 1\n");
    spit(repo() / "lib/door.py", "class Door:\n    def open(self):\n        return 2\n");
    spit(repo() / "lib/gate.py", "class Gate:\n    def lift(self):\n        return 2\n");
    start();
    for (const std::string query :
         {"lib/till.py open", "till.py open", "open lib/till.py", "./lib/till.py:2 open"}) {
        SCOPED_TRACE(query);
        const auto r = explore(query);
        EXPECT_EQ(listed(r), std::vector<std::string>{"lib/till.py"}) << r.text;
        EXPECT_EQ(shown(r), std::vector<std::string>{"lib/till.py"}) << r.text;
    }
    // A file without it says nothing of which is meant.
    EXPECT_EQ(listed(explore("lib/gate.py open")).size(), 2U);
}

// `Till open`: the `open` of Till is meant, and Till itself, whose constructor has its name.
TEST_F(EngineMcpExploreOrder, AClassNamedBesideItsMethodIsShownWithIt) {
    spit(repo() / "lib/Till.java", "class Till {\n  Till(int n) {}\n\n  void open() {}\n}\n");
    spit(repo() / "lib/Door.java", "class Door {\n  void open() {}\n}\n");
    start();
    const auto r = explore("Till open");
    EXPECT_TRUE(has(r, "(lib/Till.java:1)")) << r.text;
    EXPECT_TRUE(has(r, "(lib/Till.java:4)")) << r.text;
    EXPECT_EQ(listed(r), std::vector<std::string>{"lib/Till.java"}) << r.text;
}

// A name written as code is what is meant; the plain words around it are English first.
TEST_F(EngineMcpExploreOrder, WhatIsWrittenAsCodeComesBeforeAPlainWord) {
    spit(repo() / "app/scale.py", "class Scale:\n    def below(self):\n        return 1\n");
    spit(repo() / "config/limits.yml", "watch:\n  max_wait: 10\n  quiet: 2\n");
    start();
    const auto r = explore("watch.max_wait is below watch.quiet");
    EXPECT_EQ(first(listed(r)), "config/limits.yml") << r.text;
    EXPECT_EQ(first(shown(r)), "config/limits.yml") << r.text;
}

// A product's name is written in a question as the product writes it. That tests have a helper
// called like it, spelled otherwise, is chance: the question is what is asked.
TEST_F(EngineMcpExploreOrder, AProductsNameInAQuestionIsNoTestHelper) {
    spit(repo() / "src/plans.ts",
         "/** Which listed ids are a newer version of a model an account names. */\n"
         "export function newerVersions(named: string[], listed: string[]) {\n"
         "  return listed.filter((id) => !named.includes(id));\n}\n");
    spit(repo() / "src/fake_clock.ts", "export class Clock {\n  now() { return 1; }\n}\n");
    spit(repo() / "test/clock.test.ts",
         "class FakeClock {\n  advance() { return 1; }\n}\nnew FakeClock().advance();\n");
    for (const std::string n : {"1", "2", "3", "4", "5", "6", "7", "8", "9"}) {
        spit(repo() / ("test/t" + n + ".test.ts"),
             "const paybridge = (id: string) => ({ id, n: " + n + " });\npaybridge('a');\n");
    }
    start();
    for (const std::string name : {"PayBridge", "paybridge", "Paybridge"}) {
        SCOPED_TRACE(name);
        const auto query =
            "which newer versions of a listed model does the " + name + " account gain";
        const auto r = explore(query);
        EXPECT_EQ(first(listed(r)), "src/plans.ts") << r.text;
        EXPECT_EQ(first(shown(r)), "src/plans.ts") << r.text;
        const auto found = call("search", R"({"query":")" + query + R"("})").text;
        EXPECT_LT(found.find("src/plans.ts"), found.find("test/t")) << found;
    }
    // Spelled as it is defined, a name is meant, in the tests too; and so it is on its own.
    EXPECT_EQ(first(listed(explore("how does FakeClock advance"))), "test/clock.test.ts");
    EXPECT_EQ(listed(explore("PayBridge")).size(), 8U);
}

// `Node` in a list of runtimes, `files` in a sentence: a word that is also some definition's
// name is a word of the question, and what answers most of the question comes first.
TEST_F(EngineMcpExploreOrder, AWordThatIsAlsoANameIsAWordOfTheQuestion) {
    spit(repo() / "src/runtime.ts",
         "/** Which runtime this is. */\nexport function getRuntimeKey(): string {\n"
         "  const agent = navigator.userAgent;\n  return agent.toLowerCase();\n}\n");
    for (const std::string tree : {"trie", "regexp", "linear"}) {
        spit(repo() / ("src/" + tree + "/node.ts"),
             "export class Node {\n  children: Node[] = [];\n  insert(path: string) {\n"
             "    this.children.push(new Node());\n    return path;\n  }\n}\n");
    }
    // Two of the four examples, and nothing of what is asked.
    spit(repo() / "src/cloudflare-workers/serve.ts",
         "export function serveWorkers(path: string) {\n  const at = path;\n  return at;\n}\n");
    spit(repo() / "src/hooks.ts", "export type UpdateStateFunction = () => void;\n"
                                  "export type HashFunction = () => void;\n");
    spit(repo() / "lib/upload.py", "class PartLimitError(Exception):\n    \"\"\"An upload has more "
                                   "files than are let in.\"\"\"\n"
                                   "    pass\n\n\nclass NameTooLongError(Exception):\n    pass\n");
    spit(repo() / "docs/doc.css", ".files { color: red }\n.many { color: blue }\n");
    start();
    for (const std::string query :
         {"which function detects the runtime (Node, Deno, Bun, Cloudflare Workers)",
          "what function says which runtime this is: Node, Deno or Bun"}) {
        SCOPED_TRACE(query);
        const auto r = explore(query);
        EXPECT_EQ(first(listed(r)), "src/runtime.ts") << r.text;
        EXPECT_EQ(first(shown(r)), "src/runtime.ts") << r.text;
    }
    for (const std::string query : {"what happens when an upload has too many files",
                                    "where is an upload with too many files refused"}) {
        SCOPED_TRACE(query);
        const auto r = explore(query);
        EXPECT_EQ(first(listed(r)), "lib/upload.py") << r.text;
        EXPECT_TRUE(has(r, "- `PartLimitError` (lib/upload.py:1)")) << r.text;
        EXPECT_FALSE(has(r, "(docs/doc.css:")) << r.text;
    }
    // Asked for as such, each is what is meant.
    EXPECT_EQ(listed(explore("Node")).size(), 3U);
    EXPECT_EQ(first(listed(explore("how does the Node insert a path"))).substr(0, 4), "src/");
    EXPECT_EQ(first(listed(explore("which css class colors files"))), "docs/doc.css");
}

// What a budget leaves out first is what is said about the answer, not the answer.
TEST_F(EngineMcpExploreOrder, ASmallBudgetStillHasTheSourceAskedFor) {
    std::string body = "def settle_ledger(ledger):\n";
    for (int i = 0; i < 40; ++i) {
        body += "    ledger.post(entry_number=" + std::to_string(i) +
                ", amount=" + std::to_string(i * 100) + ")\n";
    }
    std::string uses = "from lib.settle import settle_ledger\n";
    for (int i = 0; i < 30; ++i) {
        uses += "\n\ndef a_rather_long_name_for_the_caller_number_" + std::to_string(i) +
                "(ledger):\n    return settle_ledger(ledger)  # one of very many of its callers\n";
    }
    spit(repo() / "lib/settle.py", body);
    spit(repo() / "app/uses.py", uses);
    for (const std::string name : {"a", "b", "c", "d", "e"}) {
        spit(
            repo() / ("lib/" + name + ".py"),
            "def settle(ledger):\n    return ledger\n\n\ndef ledger(settle):\n    return settle\n");
    }
    start();
    for (const std::string query : {"settle_ledger", "settle ledger", "Settle Ledger"}) {
        for (const int budget : {2000, 3000, 5000, 8000}) {
            SCOPED_TRACE(query + " in " + std::to_string(budget));
            const auto r = explore(query, R"(,"budget_chars":)" + std::to_string(budget));
            EXPECT_LE(r.text.size(), static_cast<std::size_t>(budget));
            EXPECT_EQ(first(listed(r)), "lib/settle.py") << r.text;
            EXPECT_EQ(first(shown(r)), "lib/settle.py") << r.text;
            EXPECT_TRUE(has(r, "\n1\tdef settle_ledger(ledger):\n2\t")) << r.text;
        }
    }
}

// What the budget left out of the uses is said. Places without their code go first in there: a
// list is cut when even those are too many.
TEST_F(EngineMcpExploreOrder, UsesLeftOutForTheBudgetAreSaid) {
    for (int i = 10; i < 40; ++i) {
        spit(repo() / ("app/a_rather_long_name_for_the_caller_number_" + std::to_string(i) + ".py"),
             "from lib.pump import prime, drain\n\n\ndef caller(ledger):\n"
             "    return prime() + drain()  # one of very many callers of the two\n");
    }
    spit(repo() / "lib/pump.py", "def prime():\n    return 1\n\n\ndef drain():\n    return 2\n");
    start();
    const auto whole = explore("prime drain");
    EXPECT_TRUE(has(whole, "**Uses of `prime`** (30)")) << whole.text;
    EXPECT_TRUE(has(whole, "**Uses of `drain`** (30)")) << whole.text;
    EXPECT_TRUE(has(whole, "\n- that is all 30; ")) << whole.text;
    EXPECT_FALSE(has(whole, "budget")) << whole.text;
    const auto cut = explore("prime drain", R"(,"budget_chars":3500)");
    EXPECT_TRUE(has(cut, "1\tdef prime():")) << cut.text;
    EXPECT_TRUE(has(cut, "5\tdef drain():")) << cut.text;
    EXPECT_TRUE(has(cut, "**Uses of `prime`** (30)")) << cut.text;
    EXPECT_TRUE(has(cut, "\n- cut to the budget: `relations` with direction references has all 30"))
        << cut.text;
    EXPECT_FALSE(has(cut, "that is all")) << cut.text;
}

// A route is asked for as a client writes it: with its method or without, with a value where
// the server has a parameter, and with the prefix it is mounted under or without.
TEST_F(EngineMcpExploreOrder, ARouteIsFoundByItsPath) {
    spit(repo() / "web/routes.js", "const express = require('express');\nconst app = express();\n\n"
                                   "function pauseQueue(req, res) { res.end(); }\n"
                                   "function listQueues(req, res) { res.end(); }\n\n"
                                   "app.get('/', listQueues);\n"
                                   "app.get('/api/queues', listQueues);\n"
                                   "app.post('/api/queues/:name/pause', pauseQueue);\n");
    spit(repo() / "web/client.js",
         "class Client {\n  post(path) { return path; }\n  get(path) { return path; }\n"
         "  queues() { return this.get('/queues'); }\n"
         "  pause(name) { return this.post(name); }\n}\n");
    start();
    for (const std::string query :
         {"POST /api/queues/:name/pause", "/api/queues/:name/pause", "/api/queues/{name}/pause",
          "POST /api/queues/default/pause", "queues/:name/pause", "/admin/api/queues/mail/pause",
          "what handles POST /api/queues/:name/pause"}) {
        SCOPED_TRACE(query);
        const auto r = explore(query);
        EXPECT_TRUE(has(r, "status: ok")) << r.text;
        // Of `what handles ..` one word is no name; the route is never among those.
        EXPECT_FALSE(
            query.starts_with("what")
                ? std::regex_search(r.text, std::regex(R"re(no exact match for "[^"]*", )re"))
                : has(r, "no exact match"))
            << r.text;
        EXPECT_EQ(first(shown(r)), "web/routes.js") << r.text;
        const auto names = each(r.text, R"(\n- `([^`]+)` \()");
        EXPECT_EQ(first(names), "POST /api/queues/:name/pause") << r.text;
        const auto found = call("search", R"({"query":")" + query + R"("})").text;
        EXPECT_LT(found.find("route POST /api/queues/:name/pause"), found.find(" method "))
            << found;
    }
    // The method tells two routes of one path apart, and no file is taken for a route.
    EXPECT_EQ(first(each(explore("GET /api/queues").text, R"(\n- `([^`]+)` \()")),
              "GET /api/queues");
    EXPECT_EQ(first(each(explore("GET /").text, R"(\n- `([^`]+)` \()")), "GET /");
    EXPECT_FALSE(has(explore("web/client.js"), "- `GET /api/queues` (web/routes.js"));
}

} // namespace
