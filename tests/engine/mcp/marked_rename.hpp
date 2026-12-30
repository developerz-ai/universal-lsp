// Files that say themselves what a rename does with each place of a name: `<!open!>` is the symbol
// that is renamed, `<<open>>` is proven to be its and written, `<~open~>` is told as a question and
// not written, and an `open` without a mark is another's: neither.
#ifndef ULSP_TESTS_ENGINE_MCP_MARKED_RENAME_HPP
#define ULSP_TESTS_ENGINE_MCP_MARKED_RENAME_HPP

#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <map>
#include <ostream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {

struct MarkedRename {
    std::string test;
    std::map<std::string, std::string> files;
};

inline std::ostream& operator<<(std::ostream& out, const MarkedRename& c) {
    return out << c.test;
}

class MarkedRenames : public McpFixture, public ::testing::WithParamInterface<MarkedRename> {
protected:
    /// One file, read.
    struct Marked {
        std::string before;
        std::string after;
        std::set<int> told;   // lines
        std::set<int> silent; // that write the name and are not told
        int subject = 0;      // the line of its definition, 0 for none
    };

    /// The name between the marks of the subject.
    static std::string subject_in(const MarkedRename& c) {
        for (const auto& [path, text] : c.files) {
            if (const auto at = text.find("<!"); at != std::string::npos) {
                return text.substr(at + 2, text.find("!>", at) - at - 2);
            }
        }
        ADD_FAILURE() << c.test << " marks no subject";
        return {};
    }

    static Marked read(std::string_view text, const std::string& name, const std::string& now) {
        Marked out;
        int line = 1;
        for (std::size_t at = 0; at < text.size();) {
            const auto rest = text.substr(at);
            const auto marked = [&](char open, char close) {
                return rest.starts_with(std::string{'<', open} + name + std::string{close, '>'});
            };
            const bool subject = marked('!', '!');
            const bool told = marked('~', '~');
            if (subject || told || marked('<', '>')) {
                out.before += name;
                out.after += told ? name : now;
                out.subject = subject ? line : out.subject;
                (told ? out.told : out.silent).insert(line);
                at += name.size() + 4;
                continue;
            }
            if (rest.starts_with(name)) {
                out.silent.insert(line);
            }
            line += text[at] == '\n' ? 1 : 0;
            out.before += text[at];
            out.after += text[at++];
        }
        return out;
    }

    /// The handle of what `search` finds of `name` at `place`.
    std::string handle_at(const std::string& name, const std::string& place) {
        const auto found = call("search", R"({"query":")" + name + R"(","limit":60})").text;
        const auto at = found.find(name + " " + place + "  ");
        if (at == std::string::npos) {
            ADD_FAILURE() << name << " is not found at " << place << "\n" << found;
            return {};
        }
        const auto begin = found.rfind('\n', at) + 1;
        return found.substr(begin, found.find(' ', begin) - begin);
    }

    void writes_the_proven_and_asks_of_the_rest(const MarkedRename& c) {
        const std::string name = subject_in(c);
        const std::string now = "Unlock";
        std::map<std::string, Marked> files;
        std::string subject;
        std::string keep;
        for (const auto& [path, text] : c.files) {
            const auto& file = files[path] = read(text, name, now);
            spit(repo() / path, file.before);
            subject = file.subject != 0 ? path + ":" + std::to_string(file.subject) : subject;
            for (const int line : file.told) {
                keep += (keep.empty() ? "\"" : ",\"") + path + ":" + std::to_string(line) + "\"";
            }
        }
        start();
        const std::string ask = R"({"handle":")" + handle_at(name, subject) + R"(","new_name":")" +
                                now + R"(","apply":true)";
        auto done = call("rename", ask + "}").text;
        const auto is_told = [&](const std::string& path, int line) {
            return done.find("- " + path + ":" + std::to_string(line) + "  ") != std::string::npos;
        };
        for (const auto& [path, file] : files) {
            for (const int line : file.told) {
                EXPECT_TRUE(is_told(path, line)) << path << ":" << line << "\n" << done;
            }
            for (const int line : file.silent) {
                EXPECT_FALSE(is_told(path, line)) << path << ":" << line << "\n" << done;
            }
        }
        if (!keep.empty()) {
            EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
            done = call("rename", ask + R"(,"keep":[)" + keep + "]}").text;
        }
        EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
        for (const auto& [path, file] : files) {
            EXPECT_EQ(slurp(repo() / path), file.after) << path << "\n" << done;
        }
    }
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_MCP_MARKED_RENAME_HPP
