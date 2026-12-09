// Recorded client sessions replayed against the server: the `initialize`
// shapes VS Code, Neovim and Helix actually send, then the requests an
// editor makes on open. Each line of tests/engine/lsp/sessions/<client>.jsonl
// is one step:
//
//   {"send": <message>}             a client message, `${ROOT}` -> the workspace URI
//   {"open": "<path>", "languageId": "<id>"}   didOpen with the fixture file's text
//   {"expect": <message>}           the server sends a message containing this
//                                   (objects: these keys, recursively; arrays:
//                                   same length, element-wise) — matched by `id`,
//                                   or by `method` and `params.uri` for notifications
//   {"advance_ms": <n>}             move the fake clock (the diagnostics debounce)
//   {"exit_code": <n>}              the session's exit code now
#include "lsp_fixture.hpp"

#include <fstream>

namespace ulsp::test {
namespace {

std::string replace_all(std::string text, const std::string& from, const std::string& to) {
    for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at)) {
        text.replace(at, from.size(), to);
        at += to.size();
    }
    return text;
}

/// Why `actual` does not contain `expected` ("" when it does).
std::string mismatch(const rpc::JsonValue& expected, const rpc::JsonValue& actual,
                     const std::string& path) {
    if (!actual.present()) {
        return path + ": missing";
    }
    if (expected.is_object()) {
        if (!actual.is_object()) {
            return path + ": expected an object";
        }
        for (yyjson_obj_iter it = yyjson_obj_iter_with(expected.raw());
             auto* key = yyjson_obj_iter_next(&it);) {
            const std::string name = yyjson_get_str(key);
            const std::string why =
                mismatch(expected.field(name), actual.field(name), path + "." + name);
            if (!why.empty()) {
                return why;
            }
        }
        return "";
    }
    if (expected.is_array()) {
        if (!actual.is_array()) {
            return path + ": expected an array";
        }
        const auto e = expected.elements();
        const auto a = actual.elements();
        if (e.size() != a.size()) {
            return path + ": " + std::to_string(a.size()) + " elements, expected " +
                   std::to_string(e.size());
        }
        for (std::size_t i = 0; i < e.size(); ++i) {
            const std::string why = mismatch(e[i], a[i], path + "[" + std::to_string(i) + "]");
            if (!why.empty()) {
                return why;
            }
        }
        return "";
    }
    return yyjson_equals(expected.raw(), actual.raw()) ? "" : path + ": value differs";
}

class LspReplay : public LspFixture, public testing::WithParamInterface<const char*> {
protected:
    void replay(const fs::path& file) {
        start_server();
        const std::string root = lsp::path_to_uri(fs::canonical(repo()));
        std::ifstream in(file);
        ASSERT_TRUE(in) << file;
        std::string line;
        std::size_t number = 0;
        while (std::getline(in, line)) {
            ++number;
            if (line.empty()) {
                continue;
            }
            const std::string step = replace_all(line, "${ROOT}", root);
            const auto doc = rpc::JsonDoc::parse(step);
            const rpc::JsonValue s = doc.root();
            const std::string where = file.filename().string() + ":" + std::to_string(number);
            if (s.field("send").present()) {
                // A server-side wait the session asks for must end before the
                // harness stops listening for its answer.
                const rpc::JsonValue timeout = s.require("send").field("params").field("timeoutMs");
                if (timeout.present()) {
                    ASSERT_LE(std::chrono::milliseconds{timeout.as_int()}, settle_limit)
                        << where << ": timeoutMs over settle_limit (tests/engine/rpc/harness.hpp)";
                }
                rpc::MutDoc d;
                dispatcher_.receive(d.write(d.copy(s.require("send"))));
            } else if (s.field("open").present()) {
                const std::string path(s.require("open").as_string());
                open(root + "/" + path, slurp(repo() / path),
                     std::string(s.require("languageId").as_string()));
            } else if (s.field("advance_ms").present()) {
                clock_.advance(std::chrono::milliseconds{s.require("advance_ms").as_int()});
            } else if (s.field("exit_code").present()) {
                EXPECT_EQ(dispatcher_.lifecycle().exit_code(), s.require("exit_code").as_int())
                    << where;
            } else {
                expect(s.require("expect"), where);
            }
        }
    }

    void expect(const rpc::JsonValue& expected, const std::string& where) {
        const rpc::JsonValue id = expected.field("id");
        const rpc::JsonValue method = expected.field("method");
        std::string closest;
        // A response is judged as soon as its id arrives; a notification may
        // come several times (diagnostics per version): wait for a match.
        const std::string found = log_.wait(
            [&](const rpc::JsonValue& m) {
                if (id.present()) {
                    if (!m.field("id").present() || m.field("method").present() ||
                        !yyjson_equals(m.require("id").raw(), id.raw())) {
                        return false;
                    }
                    closest = mismatch(expected, m, "$");
                    return true;
                }
                if (!m.field("method").present() ||
                    m.require("method").as_string() != method.as_string()) {
                    return false;
                }
                closest = mismatch(expected, m, "$");
                return closest.empty();
            },
            where);
        EXPECT_FALSE(found.empty()) << where << ": " << closest;
        EXPECT_TRUE(closest.empty()) << where << ": " << closest << "\n  got: " << found;
    }
};

TEST_P(LspReplay, Session) {
    replay(fs::path(ULSP_LSP_SESSIONS) / (std::string(GetParam()) + ".jsonl"));
}

INSTANTIATE_TEST_SUITE_P(Clients, LspReplay, testing::Values("vscode", "neovim", "helix"),
                         [](const testing::TestParamInfo<const char*>& param) {
                             return std::string(param.param);
                         });

} // namespace
} // namespace ulsp::test
