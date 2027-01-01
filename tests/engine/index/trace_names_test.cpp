// Which definition a frame is in, by the function that the trace names, where the number of its
// line says another one.
#include "engine/index/trace.hpp"
#include "index_fixture.hpp"

#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using Named = indexer::ResolvedFrame::Named;
using Frames = std::vector<std::pair<std::string, Named>>;

class TraceNames : public IndexFixture {
protected:
    /// The definition of each frame of `trace`, and how it was told, in a workspace that has `text`
    /// at `path`.
    Frames frames(const std::string& path, const std::string& text, const std::string& trace) {
        spit(repo() / path, text);
        const auto index = open();
        index->load_answers(); // the same text again changes nothing: settle() reads no cache then
        const auto snap = index->settle().snapshot;
        Frames out;
        for (const auto& each :
             indexer::resolve_trace(*snap, repo(), indexer::parse_trace(trace))) {
            out.emplace_back(each.symbol ? std::string(snap->symbols().qualified_name(*each.symbol))
                                         : std::string(),
                             each.named);
        }
        return out;
    }
};

// Of two frames of one line the first was taken for one of the runtime's, as Ruby's `each` is, and
// its name was not looked at: both were `inner`, which stands at that line since.
TEST_F(TraceNames, TwoFramesOfOneLineAreTwoFunctions) {
    const std::string text = "def inner():\n    raise KeyError\n\n\ndef outer():\n"
                             "    return inner()\n";
    EXPECT_EQ(frames("app.py", text,
                     "  File \"app.py\", line 2, in outer\n  File \"app.py\", line 2, in inner\n"),
              (Frames{{"outer", Named::elsewhere}, {"inner", Named::there}}));
}

// Ruby's own `each` has the place that calls it, whatever else is called so in the file.
TEST_F(TraceNames, AMethodOfRubysOwnIsWhereItIsCalled) {
    EXPECT_EQ(frames("till.rb", "def each\nend\n\ndef open(all)\n  all.each { |x| x }\nend\n",
                     "till.rb:5:in `each'\ntill.rb:5:in `open'\n"),
              (Frames{{"open", Named::there}, {"open", Named::there}}));
    // So it is where that one frame was pasted, for its line calls it. Another name moved.
    const std::string text = "def each\nend\n\ndef open(all)\n  all.each { |x| x }\nend\n";
    EXPECT_EQ(frames("till.rb", text, "till.rb:5:in `each'\n"), (Frames{{"open", Named::there}}));
    EXPECT_EQ(frames("till.rb", text + "\ndef shut\nend\n", "till.rb:5:in `shut'\n"),
              (Frames{{"shut", Named::elsewhere}}));
}

// Of two methods on one line the frame of the first has the place of the second's too.
TEST_F(TraceNames, TwoMethodsOfRubyOnOneLineAreTwo) {
    EXPECT_EQ(frames("till.rb", "def b; raise; end; def a; b; end\na\n",
                     "till.rb:1:in `b'\ntill.rb:1:in `a'\n"),
              (Frames{{"b", Named::there}, {"a", Named::there}}));
    // Each alone too: a log may have one line of the trace.
    for (const std::string name : {"b", "a"}) {
        EXPECT_EQ(frames("till.rb", "def b; raise; end; def a; b; end\na\n",
                         "till.rb:1:in `" + name + "'\n"),
                  (Frames{{name, Named::there}}));
    }
}

// `#open` is another method than `open`. A frame may call either without the mark.
TEST_F(TraceNames, APrivateMethodOfAScriptIsNotThePublicOneOfItsName) {
    const std::string text = "class Desk {\n  open() { return this.#open(); }\n"
                             "  #open() { throw 1; }\n}\n";
    EXPECT_EQ(frames("desk.ts", text, "    at Desk.#open (desk.ts:2:12)\n"),
              (Frames{{"Desk.#open", Named::elsewhere}}));
    EXPECT_EQ(frames("desk.ts", text, "    at Desk.open (desk.ts:3:14)\n"),
              (Frames{{"Desk.#open", Named::there}}));
}

// `get_Total` is what .NET calls the getter of a property, and a name that a method may have.
TEST_F(TraceNames, AnAccessorsNameIsAMethodsWhereThereIsOne) {
    const std::string method = "class Till\n{\n    int Total() { return 1; }\n"
                               "    int get_Total() { return 2; }\n"
                               "    int Other() { return 3; }\n}\n";
    EXPECT_EQ(frames("Till.cs", method,
                     "   at Till.get_Total() in Till.cs:line 5\n"
                     "   at Till.get_Total() in Till.cs:line 4\n"
                     "   at Till.get_Total() in Till.cs:line 3\n"
                     "   at Till.Total() in Till.cs:line 5\n"),
              (Frames{{"Till.get_Total", Named::elsewhere},
                      {"Till.get_Total", Named::there},
                      {"Till.get_Total", Named::elsewhere},
                      {"Till.Total", Named::elsewhere}}));
    const std::string property = "class Desk\n{\n    int Total { get { return 1; } }\n"
                                 "    int Other() { return 3; }\n}\n";
    EXPECT_EQ(frames("Desk.cs", property,
                     "   at Desk.get_Total() in Desk.cs:line 4\n"
                     "   at Desk.get_Total() in Desk.cs:line 3\n"),
              (Frames{{"Desk.Total", Named::elsewhere}, {"Desk.Total", Named::there}}));
    // Another class of the file may have a method of the accessor's name.
    EXPECT_EQ(frames("Both.cs", property + "class Vault\n{\n    int get_Total() { return 4; }\n}\n",
                     "   at Desk.get_Total() in Both.cs:line 3\n"),
              (Frames{{"Desk.Total", Named::there}}));
    EXPECT_EQ(frames("Both.cs", property + "class Vault\n{\n    int get_Total() { return 4; }\n}\n",
                     "   at Desk.get_Total() in Both.cs:line 4\n"
                     "   at Desk.get_Total() in Both.cs:line 8\n"
                     "   at Vault.get_Total() in Both.cs:line 3\n"),
              (Frames{{"Desk.Total", Named::elsewhere},
                      {"Desk.Total", Named::elsewhere},
                      {"Vault.get_Total", Named::elsewhere}}))
        << "whatever is at that line since";
}

// Two classes of one file have an `open`, and the trace says whose it was.
TEST_F(TraceNames, AMethodIsOfTheClassThatTheTraceNames) {
    EXPECT_EQ(frames("Till.java",
                     "class Till {\n  void open() {}\n  static class Desk {\n    void open() {}\n"
                     "  }\n}\n",
                     "\tat Till$Desk.open(Till.java:4)\n\tat Till.open(Till.java:4)\n"),
              (Frames{{"Till.Desk.open", Named::there}, {"Till.open", Named::elsewhere}}));
    // V8 has the class of the object there: `open` of the base, which that of `Desk` calls.
    EXPECT_EQ(frames("till.js",
                     "class Till {\n  open() { throw 1; }\n}\nclass Desk extends Till {\n"
                     "  open() { super.open(); }\n}\n",
                     "    at Desk.open (till.js:2:12)\n    at Desk.open (till.js:5:18)\n"),
              (Frames{{"Till.open", Named::there}, {"Desk.open", Named::there}}));
}

// `Till` alone is the class, or its constructor.
TEST_F(TraceNames, ADestructorIsNoConstructor) {
    EXPECT_EQ(frames("src/till.cc",
                     "struct Till {\n  Till();\n  ~Till();\n  int* n;\n};\n\n"
                     "Till::Till() { n = new int; }\n\nTill::~Till() { delete n; }\n",
                     "    #0 0x55d4 in Till::~Till() src/till.cc:9:17\n"
                     "    #1 0x55d4 in Till::~Till() src/till.cc:7:17\n"
                     "    #2 0x55d4 in Till::Till() src/till.cc:7:17\n"),
              (Frames{{"Till::~Till", Named::there},
                      {"Till::~Till", Named::elsewhere},
                      {"Till::Till", Named::there}}));
}

} // namespace
} // namespace ulsp::test
