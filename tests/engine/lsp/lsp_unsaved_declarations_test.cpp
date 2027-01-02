// C and C++ declare a function and have its body further down, and both take the same. One of the
// two is deleted in an editor, and nothing is saved: the other is what it was, with its calls and
// uses.
#include "lsp_unsaved_fixture.hpp"

#include <algorithm>
#include <string>

namespace ulsp::test {
namespace {

class LspUnsavedDeclarations : public LspBuffers {
protected:
    void SetUp() override {
        show({{"dock/kit.hpp", "#pragma once\nint helper(int);\n"},
              {"dock/trimmer.cpp", "#include \"kit.hpp\"\nint trimmer(int);\nint other(int);\n"
                                   "int trimmer(int x) { return helper(x); }\n"},
              {"dock/go.cpp", "int trimmer(int);\nint go() { return trimmer(1); }\n"},
              {"hold/keel.c", "int helm(int);\nint keel(int);\nint mast(int);\n"
                              "int keel(int x) { return helm(x); }\n"},
              {"hold/use.c", "int keel(int);\nint use(void) { return keel(1); }\n"}});
    }

    /// Whether the one call in the function at `from` is told with the place where it is written.
    void calls(const Loc& from, const std::string& callee) {
        const auto& [path, line, character] = from;
        const Reply r = hierarchy("outgoingCalls", path, line, character);
        ASSERT_EQ(r.result().elements().size(), 1U) << dump(r);
        const auto call = r.result().elements().at(0);
        EXPECT_EQ(call.require("to").require("name").as_string(), callee);
        EXPECT_EQ(call.require("fromRanges").elements().size(), 1U) << dump(r);
    }
};

TEST_F(LspUnsavedDeclarations, ABodyOutlivesTheDeclarationThatWasDeleted) {
    struct Case {
        std::string path;
        std::string name;
        std::string callee;
    };

    for (const auto& [path, name, callee] :
         {Case{"dock/trimmer.cpp", "trimmer", "helper"}, Case{"hold/keel.c", "keel", "helm"}}) {
        SCOPED_TRACE(path);
        calls(spot(path, name, 1), callee);
        edit(path, "int " + name + "(int);\n", "");
        const auto body = spot(path, name);
        calls(body, callee);
        EXPECT_EQ(renamed(body), all_of(name)) << refusal(body);
    }
}

// The index has an edge from the body, and there is none.
TEST_F(LspUnsavedDeclarations, ADeclarationThatIsLeftIsNotTheBodyThatWasDeleted) {
    edit("dock/trimmer.cpp", "int trimmer(int x) { return helper(x); }\n", "");
    const auto [path, line, character] = spot("dock/trimmer.cpp", "trimmer");
    EXPECT_EQ(hierarchy_ends("outgoingCalls", path, line, character), Places{});
    const auto [helper, at, column] = spot("dock/kit.hpp", "helper");
    EXPECT_EQ(hierarchy_ends("incomingCalls", helper, at, column), Places{});
}

// What was declared alone has a body by now: it is the same function.
TEST_F(LspUnsavedDeclarations, ADeclarationThatWasGivenABodyIsWhatItWas) {
    edit("dock/trimmer.cpp", "int other(int);", "int other(int x) { return trimmer(x); }");
    const auto other = spot("dock/trimmer.cpp", "other");
    EXPECT_EQ(renamed(other), Places{other}) << refusal(other);
    const auto [path, line, character] = spot("dock/trimmer.cpp", "trimmer");
    EXPECT_EQ(hierarchy_ends("incomingCalls", path, line, character),
              (Places{spot("dock/go.cpp", "go"), other}));
}

} // namespace
} // namespace ulsp::test
