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
}

} // namespace
} // namespace ulsp::test
