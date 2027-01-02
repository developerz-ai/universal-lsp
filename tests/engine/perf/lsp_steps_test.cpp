// What an editor asks of one large file, counted in steps (steps.hpp) from where the request
// begins to where its answer is sent. Each of these went through the whole file again for every
// caller, every definition or every place of a name that it answers with.
#include "../lsp/lsp_fixture.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

class LspSteps : public LspFixture {
protected:
    LspSteps() {
        fs::remove_all(repo());
        fs::create_directories(repo());
        // A request runs from its first step to its answer on one worker.
        on_request_ = [this](std::string_view, const std::stop_token&) {
            const std::scoped_lock lock(mutex_);
            asked_ = {std::this_thread::get_id(), steps()};
        };
        log_.on_send_ = [this] {
            const auto now = steps();
            const std::scoped_lock lock(mutex_);
            if (asked_ && asked_->first == std::this_thread::get_id()) {
                taken_ = now - asked_->second;
                asked_.reset();
            }
        };
    }

    ~LspSteps() override { server_.reset(); } // it calls the two above

    LspSteps(const LspSteps&) = delete;
    LspSteps& operator=(const LspSteps&) = delete;
    LspSteps(LspSteps&&) = delete;
    LspSteps& operator=(LspSteps&&) = delete;

    /// `write(directory, n)` puts files below `directory`, for each of the two sizes.
    template <class Write>
    void load(int n, const Write& write) {
        for (const int size : {n, 8 * n}) {
            write(directory(size), size);
        }
        start();
        settle_index();
    }

    static std::string directory(int n) { return "of" + std::to_string(n) + "/"; }

    void put(const std::string& path, const std::string& text) { spit(repo() / path, text); }

    /// The editor shows the file, with `line` on top of it that is not saved.
    void show(const std::string& path, const std::string& line = "") {
        if (!shown_.insert(path).second) {
            return; // growth() asks for each size again
        }
        open(uri(path), slurp(repo() / path));
        if (!line.empty()) {
            type(path, line);
        }
    }

    /// Puts `line` on top of what the editor shows of the file, as its `version`.
    void type(const std::string& path, const std::string& line, int version = 2) {
        notify("textDocument/didChange", R"({"textDocument":{"uri":")" + uri(path) +
                                             R"(","version":)" + std::to_string(version) +
                                             R"(},"contentChanges":[{"range":{"start":)" +
                                             position(0, 0) + R"(,"end":)" + position(0, 0) +
                                             R"(},"text":)" + json_string(line + "\n") + "}]}");
    }

    /// The steps of a request, asked once before: what is read once for all of them is no part of
    /// it.
    std::pair<Reply, std::uint64_t> measured(const std::string& method, const std::string& params) {
        (void)request(method, params);
        Reply reply = request(method, params);
        EXPECT_EQ(reply.error(), 0) << reply.message();
        const std::scoped_lock lock(mutex_);
        return {std::move(reply), std::exchange(taken_, 0)};
    }

    std::string document(const std::string& path) const {
        return R"({"textDocument":{"uri":")" + uri(path) + R"("}})";
    }

    /// The hierarchy item of what stands there, as the parameters of a request.
    std::string item(const std::string& path, std::uint32_t line, std::uint32_t character,
                     const std::string& of = "Call") {
        const Reply prepared =
            request("textDocument/prepare" + of + "Hierarchy", at(uri(path), line, character));
        EXPECT_EQ(prepared.result().elements().size(), 1U) << path << ":" << line;
        rpc::MutDoc d;
        return R"({"item":)" + d.write(d.copy(prepared.result().elements().at(0))) + "}";
    }

private:
    std::set<std::string> shown_;
    std::mutex mutex_; // of the two below
    std::optional<std::pair<std::thread::id, std::uint64_t>> asked_;
    std::uint64_t taken_ = 0;
};

/// `line(i)` for each of `n`.
template <class Line>
std::string lines(int n, const Line& line) {
    std::string out;
    for (int i = 0; i < n; ++i) {
        out += line(std::to_string(i)) + "\n";
    }
    return out;
}

// `dock` has a thousand callers, all in the file that the editor shows, as it was indexed or with a
// line on top that is not saved.
class LspCallSteps : public LspSteps, public testing::WithParamInterface<bool> {
protected:
    static const char* line() { return GetParam() ? "// said" : ""; }
};

TEST_P(LspCallSteps, TheCallersOfAFunction) {
    load(100, [&](const std::string& in, int n) {
        put(in + "port.ts", "export function dock() { return 1; }\n" + lines(n, [](const auto& i) {
                                return "export function moor" + i + "() { return dock(); }";
                            }));
    });
    const auto cost = [&](int n) {
        const auto path = directory(n) + "port.ts";
        show(path, line());
        const auto [reply, taken] =
            measured("callHierarchy/incomingCalls", item(path, GetParam() ? 1 : 0, 17));
        EXPECT_EQ(reply.result().elements().size(), static_cast<std::size_t>(n));
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

TEST_P(LspCallSteps, WhatAFunctionCalls) {
    load(100, [&](const std::string& in, int n) {
        put(in + "port.ts",
            "export function all() {\n" +
                lines(n, [](const auto& i) { return "  moor" + i + "();"; }) + "}\n" +
                lines(n, [](const auto& i) { return "function moor" + i + "() { return 1; }"; }));
    });
    const auto cost = [&](int n) {
        const auto path = directory(n) + "port.ts";
        show(path, line());
        const auto [reply, taken] =
            measured("callHierarchy/outgoingCalls", item(path, GetParam() ? 1 : 0, 17));
        EXPECT_EQ(reply.result().elements().size(), static_cast<std::size_t>(n));
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

INSTANTIATE_TEST_SUITE_P(Text, LspCallSteps, testing::Bool(), [](const auto& run) {
    return std::string(run.param ? "NotSaved" : "AsIndexed");
});

// A file of tests takes all that a module has, and uses each of them outside of any function. With
// 200 of them the answer took 7 s, with 400 a minute: they are few here, for a cube is counted.
TEST_F(LspSteps, TheLensesOfAModuleThatOneFileUses) {
    load(20, [&](const std::string& in, int n) {
        put(in + "port.ts", lines(n, [](const auto& i) {
                return "export function moor" + i + "() { return 1; }\nexport class Quay" + i +
                       " {\n  constructor(n: number) {}\n}";
            }));
        put(in + "port.test.ts",
            lines(n, [](const auto& i) {
                return "import { moor" + i + ", Quay" + i + " } from './port';";
            }) + lines(n, [](const auto& i) { return "moor" + i + "();\nnew Quay" + i + "(1);"; }));
    });
    const auto cost = [&](int n) {
        const auto path = directory(n) + "port.ts";
        show(path);
        const auto [reply, taken] = measured("textDocument/codeLens", document(path));
        const auto lenses = reply.result().elements();
        EXPECT_EQ(lenses.size(), static_cast<std::size_t>(n) * 3);
        std::size_t both = 0; // the import and the call
        std::size_t one = 0;  // what makes an instance, of the constructor
        for (const auto& lens : lenses) {
            const auto title = lens.require("command").require("title").as_string();
            both += title == "2 references" ? 1U : 0U;
            one += title == "1 reference" ? 1U : 0U;
        }
        EXPECT_EQ(both, static_cast<std::size_t>(n) * 2);
        EXPECT_EQ(one, static_cast<std::size_t>(n));
        return taken;
    };
    EXPECT_LE(growth(cost, 20), linear);
}

// Each function has a `run` of its own, a definition like the method: at every place of the name
// the document is asked which one that is. A parameter of the name would ask nothing: its uses are
// no references.
TEST_F(LspSteps, TheHighlightsOfANameThatIsAlsoALocal) {
    load(100, [&](const std::string& in, int n) {
        put(in + "port.ts",
            "export class Port { run() { return 1; } }\n" + lines(n, [](const auto& i) {
                return "function moor" + i + "(it: Port) { const run = () => 1; run(); it.run(); }";
            }));
    });
    const auto cost = [&](int n) {
        const auto path = directory(n) + "port.ts";
        show(path);
        const auto [reply, taken] =
            measured("textDocument/documentHighlight", at(uri(path), 0, 21));
        EXPECT_EQ(reply.result().elements().size(), static_cast<std::size_t>(n) + 1);
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// At each file that an answer comes to it asks whether an editor has that open. With 200 documents
// open who uses a function of 400 files took 64 ms, and 9 ms with one.
TEST_F(LspSteps, TheReferencesInManyFilesBesideManyOpenDocuments) {
    load(25, [&](const std::string& in, int n) {
        put(in + "port.ts", "export function dock() { return 1; }\n");
        for (int i = 0; i < n; ++i) {
            put(in + "user" + std::to_string(i) + ".ts",
                "import { dock } from './port';\nexport const moor = dock();\n");
            put(in + "idle" + std::to_string(i) + ".ts", "export const idle = 1;\n");
            put(in + "calm" + std::to_string(i) + ".ts", "export const calm = 1;\n");
        }
    });
    const auto cost = [&](int n) {
        const auto path = directory(n) + "port.ts";
        show(path);
        for (int i = 0; i < n; ++i) {
            show(directory(n) + "idle" + std::to_string(i) + ".ts");
            show(directory(n) + "calm" + std::to_string(i) + ".ts");
        }
        const auto [reply, taken] =
            measured("textDocument/references", R"({"textDocument":{"uri":")" + uri(path) +
                                                    R"("},"position":)" + position(0, 17) +
                                                    R"(,"context":{"includeDeclaration":false}})");
        EXPECT_EQ(reply.result().elements().size(), static_cast<std::size_t>(n) * 2);
        return taken;
    };
    EXPECT_LE(growth(cost, 25), linear);
}

// A buffer that is not saved, whose functions each import the name for themselves.
TEST_F(LspSteps, TheReferencesInABufferThatIsNotSaved) {
    load(100, [&](const std::string& in, int n) {
        put(in + "port.py", "def dock():\n    return 1\n");
        put(in + "moor.py", lines(n, [&](const auto& i) {
                return "def moor" + i + "():\n    from " + in.substr(0, in.size() - 1) +
                       ".port import dock\n\n    return dock()\n\n";
            }));
    });
    const auto cost = [&](int n) {
        const auto path = directory(n) + "port.py";
        show(path);
        show(directory(n) + "moor.py", "# said");
        const auto [reply, taken] =
            measured("textDocument/references", R"({"textDocument":{"uri":")" + uri(path) +
                                                    R"("},"position":)" + position(0, 5) +
                                                    R"(,"context":{"includeDeclaration":false}})");
        EXPECT_EQ(reply.result().elements().size(), static_cast<std::size_t>(n) * 2);
        return taken;
    };
    EXPECT_LE(growth(cost, 100), linear);
}

// Every file that uses a name was parsed again, for each request, once the file that defines it had
// a line that was not saved: 5 s for a method of Django, where the index alone needs 40 ms. That is
// linear too, so it is measured by what the same request takes while all is saved.
TEST_F(LspSteps, AnUnsavedLineBesideADefinitionHasNobodyWhoUsesItReadAgain) {
    put("port.py", "class Quay:\n    def dock(self):\n        return 1\n\n\n"
                   "def moor():\n    return Quay().dock()\n");
    constexpr int users = 60;
    for (int i = 0; i < users; ++i) {
        put("user" + std::to_string(i) + ".py",
            "from port import Quay, moor\n\n\nclass Pier(Quay):\n    pass\n\n\n"
            "def go(quay: Quay):\n    return quay.dock() + moor()\n");
    }
    start();
    settle_index();
    show("port.py");

    struct Asked {
        std::string what;
        std::string method;
        std::uint32_t line;
        std::uint32_t character;
        std::uint64_t saved = 0;
    };

    std::vector<Asked> all{{"a method", "textDocument/references", 1, 8},
                           {"a function", "textDocument/references", 5, 4},
                           {"a class", "textDocument/references", 0, 6},
                           {"a new name", "textDocument/rename", 5, 4},
                           {"who calls it", "callHierarchy/incomingCalls", 5, 4},
                           {"what is built on it", "typeHierarchy/subtypes", 0, 6}};
    const auto cost = [&](const Asked& asked, std::uint32_t down) {
        const auto line = asked.line + down;
        std::string params = R"({"textDocument":{"uri":")" + uri("port.py") + R"("},"position":)" +
                             position(line, asked.character) +
                             R"(,"context":{"includeDeclaration":true},"newName":"tie"})";
        if (!asked.method.starts_with("textDocument")) {
            const bool types = asked.method.starts_with("type");
            params = item("port.py", line, asked.character, types ? "Type" : "Call");
        }
        const auto [reply, taken] = measured(asked.method, params);
        if (asked.method != "textDocument/rename") {
            EXPECT_GE(reply.result().elements().size(), static_cast<std::size_t>(users));
        }
        return taken;
    };
    for (auto& asked : all) {
        asked.saved = cost(asked, 0);
    }
    type("port.py", "# said");
    for (const auto& asked : all) {
        EXPECT_LE(cost(asked, 1), 3 * asked.saved) << asked.what;
    }
}

// What an open text declares is known. A jump from a name that the index proves nothing of, a
// function of the C library that another file has one like, extracted the text again where it was
// not saved: 150 ms for the 7,500 lines of Redis' server.c.
TEST_F(LspSteps, AJumpInAnUnsavedTextExtractsItNoSecondTime) {
    put("tide.c", "static int tide(int n) { return n; }\nint ebb(void) { return tide(1); }\n");
    put("port.c", "int dock(void) { return tide(1); }\n" + lines(300, [](const auto& i) {
                      return "int moor" + i + "(int n) { return n > " + i + " ? dock() : n; }";
                  }));
    start();
    settle_index();
    show("port.c");
    const auto cost = [&](std::uint32_t line) {
        return measured("textDocument/definition", at(uri("port.c"), line, 25)).second;
    };
    const auto saved = cost(0);
    type("port.c", "// said");
    // 28 times it is, for the definitions are found in the index again. It was 725 times.
    EXPECT_LE(cost(1), 60 * saved);
}

// For each method of the chain all that is above and below it was gone through once more, as soon
// as a file was open that was never saved, whatever that said.
TEST_F(LspSteps, AFileThatHasNothingToDoWithAMethodCostsItsRenameNothing) {
    constexpr int classes = 15;
    put("dock.ts",
        "export class Quay0 { dock() { return 0; } }\n" + lines(classes, [](const auto& i) {
            return "export class Quay" + std::to_string(std::stoi(i) + 1) + " extends Quay" + i +
                   " { dock() { return 1; } }";
        }));
    start();
    settle_index();
    show("dock.ts");
    const auto cost = [&] {
        const auto params = at(uri("dock.ts"), 0, 22);
        const auto [reply, taken] = measured(
            "textDocument/rename", params.substr(0, params.size() - 1) + R"(,"newName":"tie"})");
        return taken;
    };
    const auto saved = cost();
    open(uri("other.ts"), "export function idle() { return 1; }\n");
    // 1.05 times it is, and was 1.42 times.
    EXPECT_LE(5 * cost(), 6 * saved);
}

// Each module that an unsaved text calls something of was read as a tree, for it writes the name
// that is asked about, somewhere: in vscode's source who calls `Disposable` took 1.2 s with three
// such texts, and 1 ms without. What a module declares itself is no other name of anything.
TEST_F(LspSteps, WhoCallsAFunctionReadsNoModuleThatHasItsOwnOfWhatItGives) {
    constexpr int modules = 40;
    put("quay.ts", "export function dock() { return 1; }\n");
    const auto part = [](const auto& i) {
        return "import { dock } from './quay';\nexport function moor" + i +
               "() { return dock(); }\n" + lines(50, [](const auto& k) {
                   return "function idle" + k + "() { return " + k + "; }";
               });
    };
    for (int i = 0; i < modules; ++i) {
        put("part" + std::to_string(i) + ".ts", part(std::to_string(i)));
    }
    put("all.ts",
        lines(modules,
              [](const auto& i) { return "import { moor" + i + " } from './part" + i + "';"; }) +
            "export function all() {\n" +
            lines(modules, [](const auto& i) { return "  moor" + i + "();"; }) + "}\n");
    start();
    settle_index();
    show("quay.ts");
    show("all.ts");
    const auto cost = [&] {
        const auto [reply, taken] = measured("callHierarchy/incomingCalls", item("quay.ts", 0, 17));
        EXPECT_EQ(reply.result().elements().size(), static_cast<std::size_t>(modules));
        return taken;
    };
    const auto saved = cost();
    type("all.ts", "// said");
    EXPECT_LE(cost(), 3 * saved);
}

// A file imports more than it calls, and each import was followed as soon as one of them was
// called: with ten files of Python edited, of 120 imports each, who calls a function took 3.5 ms
// for that, and 0.75 ms without.
TEST_F(LspSteps, WhoCallsAFunctionFollowsTheImportsOfWhatIsCalledAlone) {
    constexpr int modules = 200;
    put("quay.ts", "export function dock() { return 1; }\n");
    for (int i = 0; i < modules; ++i) {
        put("part" + std::to_string(i) + ".ts",
            "export function moor" + std::to_string(i) + "() { return 1; }\n");
    }
    put("all.ts", "import { dock } from './quay';\n" +
                      lines(modules,
                            [](const auto& i) {
                                return "import { moor" + i + " } from './part" + i + "';";
                            }) +
                      "export function all() {\n  dock();\n  return [\n" +
                      lines(modules, [](const auto& i) { return "    moor" + i + ","; }) +
                      "  ];\n}\n");
    start();
    settle_index();
    show("quay.ts");
    show("all.ts", "// said");
    const auto cost = [&] {
        const auto [reply, taken] = measured("callHierarchy/incomingCalls", item("quay.ts", 0, 17));
        EXPECT_EQ(reply.result().elements().size(), 1U);
        return taken;
    };
    const auto none = cost();
    type("all.ts", "moor0();", 3);
    EXPECT_LE(2 * cost(), 3 * none);
}

} // namespace
} // namespace ulsp::test
