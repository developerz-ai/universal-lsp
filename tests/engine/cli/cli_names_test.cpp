// What the batch verbs make of a name: a handle, a qualified one, one that several symbols
// have, and what a guess may mean.
#include "cli_fixture.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;

class CliNames : public CliFixture {
protected:
    void SetUp() override { ASSERT_EQ(run({"init"}).exit, Exit::ok); }
};

TEST_F(CliNames, HandlesNameOneSymbol) {
    const auto doc = run({"search", "open_store", "--json"}).json();
    const auto hits = doc.root().require("data").require("hits").elements();
    ASSERT_FALSE(hits.empty());
    const std::string handle(hits.front().require("handle").as_string());
    const auto by_handle = run({"symbol", handle, "--json"}).json();
    const auto symbols = by_handle.root().require("data").require("symbols").elements();
    ASSERT_EQ(symbols.size(), 1U);
    EXPECT_EQ(symbols.front().require("name").as_string(), "open_store");
}

// `main` is a function of go/main.go and of src/main.ts. An answer about the one that ranks
// first read as the answer about the other.
TEST_F(CliNames, ANameOfTwoSymbolsIsAnsweredForNone) {
    for (const std::vector<std::string_view>& args :
         {std::vector<std::string_view>{"symbol", "main"},
          {"relations", "main", "--limit", "3"},
          {"path", "main", "defaults"},
          {"path", "defaults", "main"}}) {
        const auto text = run(args);
        EXPECT_EQ(text.exit, Exit::usage) << args.front();
        EXPECT_EQ(text.out, "") << args.front();
        EXPECT_NE(text.err.find("\"main\" names 2 symbols, and this is about one"),
                  std::string::npos)
            << text.err;
        EXPECT_NE(text.err.find("(go/main.go:7) #"), std::string::npos) << text.err;
        EXPECT_NE(text.err.find("(src/main.ts:4) #"), std::string::npos) << text.err;
        // Enough to choose and to ask with: how much each is used, and the command line.
        EXPECT_NE(text.err.find(", used 0 times"), std::string::npos) << text.err;
        EXPECT_NE(text.err.find("ask again with its handle: ulsp " + std::string(args.front())),
                  std::string::npos)
            << text.err;

        auto as_json = args;
        as_json.push_back("--json");
        const auto answer = run(as_json).json();
        const auto next = answer.root().require("next").elements();
        ASSERT_EQ(next.size(), 2U) << args.front();
        const auto candidates = answer.root().require("data").require("candidates").elements();
        ASSERT_EQ(candidates.size(), 2U) << "each with its place, for a script";
        for (const auto& one : candidates) {
            EXPECT_EQ(one.require("name").as_string(), "main");
            EXPECT_TRUE(one.require("handle").as_string().starts_with("#"));
        }
        for (const auto& line : next) { // the same question, about one of them
            const auto words = shell_commands(line.as_string()).front();
            const auto one = run({words.begin() + 1, words.end()});
            EXPECT_TRUE(one.exit == Exit::ok || one.exit == Exit::verdict_false)
                << line.as_string() << one.out << one.err;
        }
    }
}

// The one of the program is what was meant, and the answer says which it is not about.
TEST_F(CliNames, ATestsHelperOfTheSameNameIsPassedOverAndNamed) {
    spit(repo() / "tests/fakes.py", "def open_store():\n    return None\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    for (const std::vector<std::string_view>& args :
         {std::vector<std::string_view>{"symbol", "open_store"},
          {"relations", "open_store"},
          {"path", "serve", "open_store"},
          {"path", "open_store", "serve"}}) {
        const auto text = run(args);
        EXPECT_NE(text.exit, Exit::usage) << args.front() << text.err;
        EXPECT_TRUE(text.out.starts_with("\"open_store\" names 2 symbols; this is about the only "
                                         "one outside tests, and not about:\n- function "
                                         "open_store (tests/fakes.py:1) #"))
            << text.out;
        EXPECT_NE(text.out.find('\n', text.out.find("fakes.py")), std::string::npos);
        auto as_json = args;
        as_json.push_back("--json");
        const auto doc = run(as_json).json();
        const auto others = doc.root().require("data").require("passed_over").elements();
        ASSERT_EQ(others.size(), 1U) << args.front();
        EXPECT_EQ(others.front().require("path").as_string(), "tests/fakes.py");
    }
    const auto data = run({"relations", "open_store", "--json"}).json().root().require("data");
    EXPECT_EQ(data.require("subject").require("path").as_string(), "pkg/store.py");
    // What changes with a name is every symbol of it: a missed one would not be seen.
    const auto impact = run({"impact", "open_store", "--json"}).json();
    EXPECT_EQ(impact.root().require("data").require("changed").elements().size(), 2U);
}

// One class of three files, and another package's class of the same name.
TEST_F(CliNames, AClassThatSeveralFilesOpenIsAnsweredForAllItsPlaces) {
    spit(repo() / "shop/Gemfile", "");
    spit(repo() / "shop/till.rb", "class Till\n  def open; end\nend\n");
    spit(repo() / "shop/cash.rb", "class Till\n  def count; end\nend\n");
    spit(repo() / "shop/desk.rb", "class Desk\n  def till = Till.new\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    for (const std::vector<std::string_view>& args :
         {std::vector<std::string_view>{"symbol", "Till"},
          {"relations", "Till", "--allow-heuristic"},
          {"path", "Desk#till", "Till", "--allow-heuristic"}}) {
        const auto text = run(args);
        EXPECT_EQ(text.exit, Exit::ok) << args.front() << text.err;
        EXPECT_NE(text.out.find("class Till, opened in 2 places"), std::string::npos) << text.out;
        EXPECT_NE(text.out.find("shop/cash.rb:1-3 "), std::string::npos) << text.out;
        EXPECT_NE(text.out.find("shop/till.rb:1-3 "), std::string::npos) << text.out;
    }
    const auto data = [&](std::vector<std::string_view> args) {
        args.push_back("--json");
        return run(args).json();
    };
    const auto relations = data({"relations", "Till", "--allow-heuristic"});
    const auto told = relations.root().require("data");
    EXPECT_EQ(told.require("places").elements().size(), 2U);
    EXPECT_EQ(told.require("total_places").as_int(), 2);
    EXPECT_EQ(told.require("incoming").elements().size(), 1U) << "one user, whichever place";
    EXPECT_TRUE(told.require("overloads").elements().empty());
    EXPECT_EQ(data({"symbol", "Till"}).root().require("data").require("total").as_int(), 2);
    const auto path = data({"path", "Desk#till", "Till", "--allow-heuristic"});
    EXPECT_EQ(path.root().require("data").require("to_places").elements().size(), 2U);
    EXPECT_TRUE(path.root().require("data").require("from_places").elements().empty());
    const auto other = data({"relations", "open_store"});
    EXPECT_TRUE(other.root().require("data").require("places").elements().empty());
    EXPECT_EQ(other.root().require("data").require("total_places").as_int(), 0);

    for (int i = 10; i < 35; ++i) {
        spit(repo() / "shop" / ("wide" + std::to_string(i) + ".rb"), "module Wide\nend\n");
    }
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto wide = data({"relations", "Wide"});
    EXPECT_EQ(wide.root().require("data").require("places").elements().size(), 20U);
    EXPECT_EQ(wide.root().require("data").require("total_places").as_int(), 25);

    spit(repo() / "bank/Gemfile", "");
    spit(repo() / "bank/till.rb", "class Till\n  def shut; end\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    EXPECT_EQ(run({"relations", "Till"}).exit, Exit::usage);
    const auto refused = data({"relations", "Till"});
    const auto candidates = refused.root().require("data").require("candidates").elements();
    ASSERT_EQ(candidates.size(), 2U);
    for (const auto& one : candidates) {
        const bool several = one.require("path").as_string().starts_with("shop/");
        EXPECT_EQ(one.field("place_count").present(), several);
    }
}

TEST_F(CliNames, AMethodOfTheOtherKindIsNamedAsWhatItIs) {
    spit(repo() / "shop/publish.rb",
         "class Publish\n  def self.call = new.call\n  def call = 1\n  def title = 2\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto said = run({"relations", "Publish.title"});
    EXPECT_EQ(said.exit, Exit::ok) << said.err;
    EXPECT_TRUE(said.out.starts_with("\"Publish.title\" names no method of the class itself; this "
                                     "is an instance's, Publish#title\n"))
        << said.out;
    const auto json = run({"symbol", "Publish.title", "--json"}).json();
    EXPECT_EQ(json.root().require("data").require("read_as").as_string(), "Publish#title");
    const auto call = run({"symbol", "Publish#call", "--json"}).json();
    const auto data = call.root().require("data");
    EXPECT_FALSE(data.field("read_as").present());
    ASSERT_EQ(data.require("symbols").elements().size(), 1U);
    EXPECT_EQ(data.require("symbols").elements().front().require("line").as_int(), 3);
}

// `error.message` may be any `message` there is: one guess, not a line for each.
TEST_F(CliNames, WhatOneGuessMayMeanIsOneLineOfTextAndEveryItemOfJson) {
    std::string classes;
    for (const char* name : {"A", "B", "C", "D", "E"}) {
        classes += "class " + std::string(name) + ":\n    def message(self):\n        return 1\n\n";
    }
    spit(repo() / "pkg/errors.py", classes + "def told(error):\n    return error.message()\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto text = run({"relations", "told", "--allow-heuristic"});
    ASSERT_EQ(text.exit, Exit::ok) << text.err;
    EXPECT_NE(text.out.find("outgoing (5)\n"), std::string::npos) << text.out;
    EXPECT_NE(text.out.find("(candidate 1 of 5) method message: 5 definitions, pkg/errors.py:2 #"),
              std::string::npos)
        << text.out;
    EXPECT_NE(text.out.find(", +2\n"), std::string::npos) << text.out;
    EXPECT_EQ(text.out.find("E.message"), std::string::npos) << text.out;
    const auto data = run({"relations", "told", "--allow-heuristic", "--json"}).json();
    EXPECT_EQ(data.root().require("data").require("outgoing").elements().size(), 5U);
    // One module in five files is called by its full name.
    for (const char* part : {"a", "b", "c", "d", "e"}) {
        spit(repo() / "lib" / (std::string(part) + ".rb"),
             "module App\n  module Notes\n    def self." + std::string(part) +
                 "\n      1\n    end\n  end\nend\n");
    }
    spit(repo() / "lib/told.rb", "module App\n  def self.told_of\n    Notes\n  end\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto module = run({"relations", "told_of", "--allow-heuristic"});
    EXPECT_NE(module.out.find("module App::Notes: 5 definitions, lib/"), std::string::npos)
        << module.out;
    // Five callers of one name are five, whatever each may have meant.
    std::string callers;
    for (const char* name : {"One", "Two", "Three", "Four", "Five"}) {
        callers += "class " + std::string(name) +
                   ":\n    def run(self, e):\n        return e.message()\n\n";
    }
    spit(repo() / "pkg/callers.py", callers);
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto incoming = run({"relations", "A.message", "--allow-heuristic"});
    for (const char* name : {"One.run", "Two.run", "Three.run", "Four.run", "Five.run"}) {
        EXPECT_NE(incoming.out.find(name), std::string::npos) << name << incoming.out;
    }
}

TEST_F(CliNames, TheImpactOfANameOfTwoSymbolsIsOfBoth) {
    const auto text = run({"impact", "main"});
    EXPECT_EQ(text.exit, Exit::ok) << text.err;
    EXPECT_NE(text.out.find("\"main\" names 2 symbols: "), std::string::npos) << text.out;
    EXPECT_NE(text.out.find("this is the impact of them all"), std::string::npos) << text.out;
    const auto doc = run({"impact", "main", "--json"}).json();
    EXPECT_EQ(doc.root().require("data").require("changed").elements().size(), 2U);
    EXPECT_EQ(run({"impact", "open_store"}).out.find(" names "), std::string::npos);
}

TEST_F(CliNames, OverloadsAreOneSymbol) {
    spit(repo() / "native/area.cpp", "int area(int side) {\n    return side * side;\n}\n\n"
                                     "int area(int a, int b) {\n    return a * b;\n}\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto symbol = run({"symbol", "area", "--json"});
    EXPECT_EQ(symbol.exit, Exit::ok) << symbol.err;
    EXPECT_EQ(symbol.json().root().require("data").require("total").as_int(), 2) << symbol.out;
    const auto relations = run({"relations", "area"});
    EXPECT_EQ(relations.exit, Exit::ok);
    EXPECT_NE(relations.out.find("\"area\" also names 1 other symbol, not answered for here"),
              std::string::npos)
        << relations.out;
    const auto data = run({"relations", "area", "--json"}).json().root().require("data");
    EXPECT_EQ(data.require("overloads").elements().size(), 1U);
}

// `join/1` and `join/2` are two functions, and an answer about one of them says which.
TEST_F(CliNames, AFunctionOfAnotherNumberOfArgumentsIsAnother) {
    spit(repo() / "lib/way.ex", "defmodule Way do\n  def join([a | _]), do: a\n"
                                "  def join([]), do: nil\n  def join(a, b), do: {a, b}\nend\n");
    spit(repo() / "lib/use.ex", "defmodule Use do\n  def one, do: Way.join([1])\n"
                                "  def two, do: Way.join(1, 2)\n  def three, do: 1 |> Way.join(2)\n"
                                "end\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto text = run({"relations", "Way.join"});
    EXPECT_NE(text.out.find("\"Way.join\" names Way.join/2 and Way.join/1; this is about "
                            "Way.join/2\n"),
              std::string::npos)
        << text.out;
    EXPECT_NE(text.out.find("- function Way.join/1 (lib/way.ex:2)"), std::string::npos) << text.out;
    const auto incoming = [&](const std::string& spec) {
        const auto data = run({"relations", spec, "--json"}).json().root().require("data");
        std::string out;
        for (const auto& each : data.require("incoming").elements()) {
            out += std::string(each.require("name").as_string()) + " ";
        }
        return out;
    };
    EXPECT_EQ(incoming("Way.join"), "Use.two Use.three ");
    EXPECT_EQ(incoming("Way.join/2"), "Use.two Use.three ");
    EXPECT_EQ(incoming("Way.join/1"), "Use.one ");
    const auto both = run({"relations", "Way.join", "--json"}).json().root().require("data");
    EXPECT_EQ(both.require("read_as").as_string(), "Way.join/2");
    EXPECT_EQ(run({"relations", "Way.join/2"}).out.find("names"), std::string::npos);
    const auto impact = run({"impact", "Way.join"});
    EXPECT_NE(impact.out.find("this is about them all"), std::string::npos) << impact.out;
}

// #161: a C++ name spelled with its own `::` qualifier names the symbol.
TEST_F(CliNames, ImpactTakesACppQualifiedName) {
    spit(repo() / "native/plugin.hpp", "namespace ulsp::plugin {\nstruct Plugin {\n    int id = "
                                       "0;\n};\n} // namespace ulsp::plugin\n");
    spit(repo() / "native/load.cpp",
         "#include \"plugin.hpp\"\n\n"
         "int load(const ulsp::plugin::Plugin& p) {\n    return p.id;\n}\n");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto r = run({"impact", "ulsp::plugin::Plugin"});
    EXPECT_EQ(r.exit, Exit::ok) << r.out << r.err;
    EXPECT_NE(r.out.find("native/load.cpp"), std::string::npos) << r.out;
}

// #136: `symbol app::Store` must name the exact symbol a `search Store` hit
// describes, even when another namespace declares the same class name.
TEST_F(CliNames, SymbolTakesTheCppQualifiedNameOfASearchHit) {
    spit(repo() / "native/stores.cpp",
         "namespace app {\nclass Store {};\n} // namespace app\n"
         "namespace other {\nclass Store {};\n} // namespace other\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok) << "cpp fixture not indexed";

    const auto search = run({"search", "Store", "--limit", "50", "--json"});
    ASSERT_EQ(search.exit, Exit::ok) << search.out << search.err;
    const auto search_doc = search.json();
    const auto hits = search_doc.root().require("data").require("hits").elements();
    const auto it = std::find_if(hits.begin(), hits.end(), [](const auto& hit) {
        return hit.require("name").as_string() == "app::Store";
    });
    ASSERT_NE(it, hits.end()) << search.out;
    const std::string handle(it->require("handle").as_string());
    const std::string path(it->require("path").as_string());
    ASSERT_FALSE(handle.empty()) << search.out;
    EXPECT_EQ(path, "native/stores.cpp") << search.out;

    const auto symbol = run({"symbol", "app::Store", "--json"});
    ASSERT_EQ(symbol.exit, Exit::ok) << symbol.out << symbol.err;
    EXPECT_EQ(symbol.out.find("no symbol matches"), std::string::npos) << symbol.out;
    const auto symbol_doc = symbol.json();
    const auto symbols = symbol_doc.root().require("data").require("symbols").elements();
    ASSERT_EQ(symbols.size(), 1U) << symbol.out;
    EXPECT_EQ(symbols.front().require("handle").as_string(), handle);
    EXPECT_EQ(symbols.front().require("path").as_string(), path);
    EXPECT_EQ(symbols.front().require("name").as_string(), "app::Store");

    // A dotted qualified lookup must still select the same symbol.
    const auto dotted = run({"symbol", "app.Store", "--json"});
    ASSERT_EQ(dotted.exit, Exit::ok) << dotted.out << dotted.err;
    const auto dotted_doc = dotted.json();
    const auto dotted_symbols = dotted_doc.root().require("data").require("symbols").elements();
    ASSERT_EQ(dotted_symbols.size(), 1U) << dotted.out;
    EXPECT_EQ(dotted_symbols.front().require("handle").as_string(), handle);
}

TEST_F(CliNames, CppSpecialNamesRoundTripWithoutFoldingPunctuation) {
    spit(repo() / "native/till.cpp", R"cpp(namespace value { struct Token {}; }
struct Till {
    ~Till() {}
    int operator[](int i) const { return i; }
    int operator()() const { return 0; }
    int operator/(int i) const { return i; }
    int operator<<(int i) const { return i; }
    int operator<<=(int i) { return i; }
    bool operator!=(int i) const { return i != 0; }
    bool operator==(int i) const { return i == 0; }
    explicit operator bool() const { return true; }
    operator unsigned long() const { return 1; }
    operator value::Token() const { return {}; }
};
)cpp");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    for (const std::string_view leaf : {"~Till", "operator[]", "operator()", "operator/",
                                        "operator<<=", "operator!=", "operator==", "operator bool",
                                        "operator unsigned long", "operator value::Token"}) {
        const std::string name = "Till::" + std::string(leaf);
        const std::string scoped = "native/till.cpp:" + name;
        for (const std::string_view query :
             {leaf, std::string_view(name), std::string_view(scoped)}) {
            SCOPED_TRACE(query);
            const auto search = run({"search", query, "--json"});
            ASSERT_EQ(search.exit, Exit::ok) << search.out << search.err;
            const auto search_doc = search.json();
            const auto hits = search_doc.root().require("data").require("hits").elements();
            ASSERT_EQ(hits.size(), 1U) << search.out;
            EXPECT_EQ(hits.front().require("name").as_string(), name);
            const auto symbol = run({"symbol", query, "--json"});
            ASSERT_EQ(symbol.exit, Exit::ok) << symbol.out << symbol.err;
            const auto symbol_doc = symbol.json();
            const auto symbols = symbol_doc.root().require("data").require("symbols").elements();
            ASSERT_EQ(symbols.size(), 1U) << symbol.out;
            EXPECT_EQ(symbols.front().require("name").as_string(), name);
            EXPECT_EQ(symbols.front().require("handle").as_string(),
                      hits.front().require("handle").as_string());
            const auto explored = run({"explore", query});
            ASSERT_EQ(explored.exit, Exit::ok) << explored.out << explored.err;
            EXPECT_NE(explored.out.find("\n- `" + name + "` (native/till.cpp:"), std::string::npos)
                << explored.out;
        }
    }
}

TEST_F(CliNames, SameArityCppSpecialOverloadsAreDistinctNamedChoices) {
    spit(repo() / "native/till.cpp", R"cpp(struct Till {
    bool operator==(const Till& other) const;
    bool operator==(int other) const { return other == 0; }
};
bool Till::operator==(const Till& other) const { return this == &other; }
)cpp");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto answer = run({"symbol", "Till::operator==", "--json"});
    ASSERT_EQ(answer.exit, Exit::usage) << answer.out << answer.err;
    const auto doc = answer.json();
    const auto choices = doc.root().require("data").require("candidates").elements();
    ASSERT_EQ(choices.size(), 2U) << answer.out;
    EXPECT_NE(choices[0].require("handle").as_string(), choices[1].require("handle").as_string());
    for (const auto& choice : choices) {
        EXPECT_EQ(choice.require("name").as_string(), "Till::operator==");
        EXPECT_EQ(choice.require("path").as_string(), "native/till.cpp");
        const auto handle = choice.require("handle").as_string();
        const auto resolved = run({"symbol", handle, "--json"});
        ASSERT_EQ(resolved.exit, Exit::ok) << resolved.out << resolved.err;
        const auto resolved_doc = resolved.json();
        const auto symbol = resolved_doc.root().require("data").require("symbols").elements();
        ASSERT_EQ(symbol.size(), 1U) << resolved.out;
        EXPECT_EQ(symbol.front().require("handle").as_string(), handle);
    }
}

} // namespace
} // namespace ulsp::test
