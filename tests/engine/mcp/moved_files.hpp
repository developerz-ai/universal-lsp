// A repository, one `rename` of a path in it, and what every file says after that. The move back
// is the proof that the index reads the new imports: it finds them by where they lead.
#ifndef ULSP_TESTS_ENGINE_MCP_MOVED_FILES_HPP
#define ULSP_TESTS_ENGINE_MCP_MOVED_FILES_HPP

#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace ulsp::test {

struct MovedFiles {
    std::string test;
    std::string from;
    std::string to;
    std::map<std::string, std::string> files;
    /// By the path a file has after the move: those that say something else, or stand elsewhere.
    std::map<std::string, std::string> after;
    /// What the answer has to say.
    std::vector<std::string> told = {};
    /// The move back makes every file what it was.
    bool back = true;
};

inline std::ostream& operator<<(std::ostream& out, const MovedFiles& c) {
    return out << c.test;
}

class FileMoves : public McpFixture {
protected:
    static std::string to_move(const std::string& from, const std::string& to,
                               const std::string& more = {}) {
        return R"({"handle":)" + render::quote(from) + R"(,"new_name":)" + render::quote(to) +
               more + "}";
    }

    ToolCall move(const std::string& from, const std::string& to, const std::string& more = {}) {
        return call("rename", to_move(from, to, more));
    }

    /// What a watcher that lost count reports: the index reads the disk again.
    void settle_disk() {
        events_->add(repo(), "", watch::WatchEvent::Kind::overflow);
        const auto settled = call("settle");
        EXPECT_NE(settled.text.find("status: ok"), std::string::npos) << settled.text;
    }

    void write_all(const std::map<std::string, std::string>& files) {
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
    }

    void expect_all(const std::map<std::string, std::string>& files, const std::string& answer) {
        for (const auto& [path, text] : files) {
            EXPECT_EQ(slurp(repo() / path), text) << path << "\n" << answer;
        }
    }

    void moves_there_and_back(const MovedFiles& c) {
        write_all(c.files);
        start();
        const auto preview = move(c.from, c.to);
        EXPECT_TRUE(preview.text.starts_with("status: preview\n")) << preview.text;
        expect_all(c.files, preview.text);
        EXPECT_FALSE(fs::exists(repo() / c.to) && c.to != c.from) << preview.text;

        const auto done = move(c.from, c.to, R"(,"apply":true)");
        ASSERT_TRUE(done.text.starts_with("status: applied\n")) << done.text;
        for (const auto& told : c.told) {
            EXPECT_NE(done.text.find(told), std::string::npos) << told << "\n" << done.text;
        }
        auto now = c.files;
        for (const auto& [path, text] : c.files) {
            if (path == c.from || path.starts_with(c.from + "/")) {
                EXPECT_FALSE(fs::exists(repo() / path)) << path << "\n" << done.text;
                now.erase(path);
                now[c.to + path.substr(c.from.size())] = text;
            }
        }
        for (const auto& [path, text] : c.after) {
            now[path] = text;
        }
        expect_all(now, done.text);
        if (!c.back) {
            return;
        }
        settle_disk();
        const auto back = move(c.to, c.from, R"(,"apply":true)");
        EXPECT_TRUE(back.text.starts_with("status: applied\n")) << back.text;
        expect_all(c.files, back.text);
    }
};

class MovedFilesTest : public FileMoves, public ::testing::WithParamInterface<MovedFiles> {};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_MCP_MOVED_FILES_HPP
