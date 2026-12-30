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
        if (line.empty()) {
            return;
        }
        notify("textDocument/didChange",
               R"({"textDocument":{"uri":")" + uri(path) +
                   R"(","version":2},"contentChanges":[{"range":{"start":)" + position(0, 0) +
                   R"(,"end":)" + position(0, 0) + R"(},"text":)" + json_string(line + "\n") +
                   "}]}");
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
    std::string item(const std::string& path, std::uint32_t line, std::uint32_t character) {
        const Reply prepared =
            request("textDocument/prepareCallHierarchy", at(uri(path), line, character));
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

} // namespace
} // namespace ulsp::test
