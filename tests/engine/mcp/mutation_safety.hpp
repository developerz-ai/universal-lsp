#ifndef ULSP_TESTS_ENGINE_MCP_MUTATION_SAFETY_HPP
#define ULSP_TESTS_ENGINE_MCP_MUTATION_SAFETY_HPP

#include "mcp_fixture.hpp"

#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::test {

class MutationSafety : public McpFixture {
protected:
    using Files = std::map<std::string, std::string>;

    Files bytes() const {
        Files out;
        for (const auto& entry : fs::recursive_directory_iterator(repo())) {
            if (entry.is_regular_file()) {
                out.emplace(entry.path().lexically_relative(repo()).generic_string(),
                            slurp(entry.path()));
            }
        }
        return out;
    }

    std::string handle_at(const std::string& name, const std::string& where) {
        const auto result = call("search", R"({"query":")" + name + R"(","limit":60})");
        const auto place = " " + where + "  ";
        std::string handle;
        for (auto at = result.text.find(place); at != std::string::npos;
             at = result.text.find(place, at + place.size())) {
            const auto begin = result.text.rfind('\n', at) + 1;
            const std::string_view line(result.text.data() + begin, at - begin);
            const auto symbol = line.substr(line.rfind(' ') + 1);
            const auto arity = symbol.rfind('/');
            const auto stem = symbol.substr(0, arity);
            if (line.starts_with('#') &&
                (stem == name || stem.ends_with("." + name) || stem.ends_with("::" + name))) {
                if (!handle.empty()) {
                    ADD_FAILURE() << "ambiguous fixture subject at " << where << '\n'
                                  << result.text;
                    return {};
                }
                handle = line.substr(0, line.find(' '));
            }
        }
        if (handle.empty()) {
            ADD_FAILURE() << "fixture setup: no " << name << " at " << where << '\n' << result.text;
        }
        return handle;
    }

    static void transcript(std::string_view tool, std::string_view request, const ToolCall& result,
                           const Files& before, const Files& after) {
        std::cout << tool << ' ' << request << '\n' << result.text << '\n';
        for (const auto& [path, text] : before) {
            const auto it = after.find(path);
            if (it == after.end() || it->second != text) {
                std::cout << path << " before:\n"
                          << text << "after:\n"
                          << (it == after.end() ? "<missing>" : it->second) << '\n';
            }
        }
        for (const auto& [path, text] : after) {
            if (!before.contains(path)) {
                std::cout << path << " before: <missing>\nafter:\n" << text << '\n';
            }
        }
        if (before == after) {
            std::cout << "all workspace bytes unchanged\n";
        }
    }

    void prepare(const Files& input) {
        // The scenario owns the whole repository, including on the first call,
        // when CliFixture has already copied the default polyglot sample.
        const auto before = bytes();
        for (const auto& [path, text] : before) {
            if (!input.contains(path)) {
                fs::remove(repo() / path);
                if (session_) {
                    events_->add(repo(), path);
                }
            }
        }
        for (const auto& [path, text] : input) {
            const auto existing = before.find(path);
            if (existing != before.end() && existing->second == text) {
                continue;
            }
            if (session_) {
                write_file(path, text);
            } else {
                spit(repo() / path, text);
            }
        }
        // A table of scenarios shares one handshake and refreshes via the watcher.
        if (session_) {
            if (before != input) {
                warm();
            }
        } else {
            start();
        }
        ASSERT_EQ(bytes(), input);
    }

    void check(const Files& input, const std::string& name, const std::string& where,
               std::string_view why, const std::string& destination = "renamed",
               const Files& after = {}, bool both = true,
               std::optional<std::string_view> delete_why = std::nullopt,
               const Files& after_delete = {}, bool force_rename = false,
               bool hard_rename_preview = true, bool hard_delete_preview = true) {
        ASSERT_NO_FATAL_FAILURE(prepare(input));
        const auto handle = handle_at(name, where);
        ASSERT_FALSE(handle.empty());
        const auto snapshot = bytes();
        const auto probe = [&](const std::string& tool, const std::string& args,
                               std::string_view blocker, const Files& expected, bool hard) {
            const auto preview_request = args + '}';
            const auto preview = call(tool, preview_request);
            const auto preview_bytes = bytes();
            transcript(tool, preview_request, preview, snapshot, preview_bytes);
            ASSERT_EQ(preview_bytes, snapshot) << preview.text;
            const auto request = args + R"(,"apply":true})";
            const auto result = call(tool, request);
            const auto now = bytes();
            transcript(tool, request, result, snapshot, now);
            EXPECT_FALSE(preview.is_error) << preview.text;
            EXPECT_FALSE(result.is_error) << result.text;
            if (!blocker.empty()) {
                EXPECT_NE(preview.text.find(blocker), std::string::npos) << preview.text;
                if (hard) {
                    EXPECT_TRUE(preview.text.starts_with("status: refused\n")) << preview.text;
                    EXPECT_EQ(preview.text.find("--- a/"), std::string::npos) << preview.text;
                    EXPECT_EQ(preview.text.find("+++ b/"), std::string::npos) << preview.text;
                    EXPECT_EQ(preview.text.find("@@ "), std::string::npos) << preview.text;
                } else {
                    EXPECT_TRUE(preview.text.starts_with("status: preview\n")) << preview.text;
                    EXPECT_NE(preview.text.find("so apply is refused"), std::string::npos)
                        << preview.text;
                }
                EXPECT_TRUE(result.text.starts_with("status: refused\n")) << result.text;
                EXPECT_NE(result.text.find(blocker), std::string::npos) << result.text;
                EXPECT_EQ(preview.text.find("\"apply\":true"), std::string::npos) << preview.text;
                EXPECT_EQ(now, snapshot);
            } else {
                EXPECT_TRUE(result.text.starts_with("status: applied\n")) << result.text;
                EXPECT_EQ(now, expected);
            }
        };
        const auto subject = R"({"handle":")" + handle + '"';
        const auto keep = force_rename ? R"(,"keep":["driver.c"])" : "";
        const auto guesses = force_rename ? R"(,"allow_heuristic":true)" : "";
        const auto rename_args = subject + R"(,"new_name":")" + destination + '"' + guesses + keep;
        probe("rename", rename_args, why, after, hard_rename_preview);
        if (both) {
            const auto current = bytes();
            if (current != snapshot) {
                for (const auto& [path, text] : current) {
                    if (!snapshot.contains(path)) {
                        fs::remove(repo() / path);
                        events_->add(repo(), path);
                    }
                }
                for (const auto& [path, text] : snapshot) {
                    write_file(path, text);
                }
                warm();
            }
            ASSERT_EQ(bytes(), snapshot);
            const auto delete_handle = handle_at(name, where);
            ASSERT_FALSE(delete_handle.empty());
            const auto delete_args = R"({"handle":")" + delete_handle + R"(","op":"delete")" + keep;
            probe("edit_symbol", delete_args, delete_why.value_or(why), after_delete,
                  hard_delete_preview);
        }
    }
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_MCP_MUTATION_SAFETY_HPP
