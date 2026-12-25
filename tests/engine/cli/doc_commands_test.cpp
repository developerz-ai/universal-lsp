// Every `ulsp ...` command the public pages show is one the built binary takes:
// the verb, its second word, each flag. A page that teaches a dead command costs
// each reader a failed run, and an agent the trust in the rest of the page.
#include "../core/temp_dir.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

/// Names a page may still show because it says they are gone.
const std::set<std::string> gone{"self-update"};

struct Command {
    std::string where;
    std::string text;
    std::vector<std::string> verbs;
    std::vector<std::string> subs;
    std::vector<std::string> flags;
};

std::vector<std::string> split(const std::string& text, char by) {
    std::vector<std::string> out;
    std::stringstream in(text);
    for (std::string part; std::getline(in, part, by);) {
        if (!part.empty()) {
            out.push_back(part);
        }
    }
    return out;
}

std::string without(std::string text, std::string_view characters) {
    std::erase_if(text, [&](char c) { return characters.find(c) != std::string_view::npos; });
    return text;
}

/// The commands in one code span or one line of a shell block.
void commands_in(const std::string& code, const std::string& where, std::vector<Command>& out) {
    static const std::regex start(
        R"((^|[|;&(]\s*|\$ )(?:[A-Z_]+=\S+ +)*(?:(?:npx -y|bunx) @developerz\.ai/ulsp(?:@\S+)?|(?:[~.\w/-]*/)?ulsp) +)");
    static const std::regex word("^[a-z][a-z-]*$");
    static const std::regex flag("--[a-z][a-z-]*");
    if (code.find("# exit 2") != std::string::npos) {
        return; // the page shows what is refused
    }
    for (auto it = std::sregex_iterator(code.begin(), code.end(), start);
         it != std::sregex_iterator(); ++it) {
        std::string rest = it->suffix();
        for (const std::string_view end : {" | ", " && ", ";", " #", " > ", "   "}) {
            rest.resize(std::min(rest.size(), rest.find(end)));
        }
        const auto tokens = split(rest, ' ');
        Command c{where, "ulsp " + rest, {}, {}, {}};
        const auto words = [&](std::size_t i, std::vector<std::string>& to) {
            if (i >= tokens.size()) {
                return;
            }
            for (const auto& alternative : split(without(tokens[i], "[]():,.'\""), '|')) {
                if (std::regex_match(alternative, word)) {
                    to.push_back(alternative);
                }
            }
        };
        words(0, c.verbs);
        words(1, c.subs);
        for (auto f = std::sregex_iterator(rest.begin(), rest.end(), flag);
             f != std::sregex_iterator(); ++f) {
            c.flags.push_back(f->str());
        }
        out.push_back(std::move(c));
    }
}

std::vector<Command> commands_of(const fs::path& page, const std::string& name) {
    std::ifstream in(page);
    EXPECT_TRUE(in) << page;
    std::vector<Command> out;
    bool fenced = false;
    bool shell = false;
    int number = 0;
    for (std::string line; std::getline(in, line);) {
        const std::string where = name + ":" + std::to_string(++number);
        const auto text = line.find_first_not_of(' ');
        if (text != std::string::npos && line.compare(text, 3, "```") == 0) {
            const std::string language = line.substr(text + 3);
            fenced = !fenced;
            shell = fenced && (language.empty() || language == "bash" || language == "sh" ||
                               language == "console");
            continue;
        }
        if (fenced) {
            if (shell) {
                commands_in(line, where, out);
            }
            continue;
        }
        // In a table a pipe inside a code span is written `\|`.
        static const std::regex span("`([^`]+)`");
        line = std::regex_replace(line, std::regex(R"(\\\|)"), "|");
        for (auto it = std::sregex_iterator(line.begin(), line.end(), span);
             it != std::sregex_iterator(); ++it) {
            commands_in((*it)[1], where, out);
        }
    }
    return out;
}

/// The pages people and agents install, configure and call ulsp from. Plans, research and
/// decisions are dated: they say what was.
std::vector<fs::path> pages() {
    const fs::path root = ULSP_REPO_ROOT;
    std::vector<fs::path> out{
        root / "README.md",
        root / "llms.txt",
        root / "SECURITY.md",
        root / "CONTRIBUTING.md",
        root / ".github/release-notes/ulsp.md",
        root / "packages/npm/ulsp/README.md",
    };
    for (const auto* dir : {"docs/engine", "docs/plugins", "packaging"}) {
        for (const auto& e : fs::recursive_directory_iterator(root / dir)) {
            if (e.path().extension() == ".md") {
                out.push_back(e.path());
            }
        }
    }
    std::ranges::sort(out);
    return out;
}

/// The built binary, asked for help only, in a home of its own.
class Ulsp {
public:
    /// What `ulsp <verb>` takes: its own help, its second word's, and its part of the whole.
    const std::string& usage(const std::string& verb, const std::string& sub) {
        const std::string key = verb + " " + sub;
        if (const auto known = usages_.find(key); known != usages_.end()) {
            return known->second;
        }
        std::string text = section(verb) + own(verb, "");
        if (!sub.empty()) {
            text += own(verb, " " + sub);
        }
        return usages_.emplace(key, std::move(text)).first->second;
    }

private:
    std::string run(const std::string& args) const {
        const std::string home = home_.path().string();
        const std::string command = "HOME='" + home + "' XDG_CACHE_HOME='" + home +
                                    "' XDG_RUNTIME_DIR='" + home + "' XDG_STATE_HOME='" + home +
                                    "' XDG_CONFIG_HOME='" + home + "' '" ULSP_BINARY "' " + args +
                                    " 2>&1 </dev/null";
        std::FILE* pipe = ::popen(command.c_str(), "r"); // NOLINT(cert-env33-c): our own binary
        if (pipe == nullptr) {
            ADD_FAILURE() << "cannot run " << command;
            return {};
        }
        std::string out;
        std::array<char, 4096> buffer{};
        for (std::size_t n = 0; (n = std::fread(buffer.data(), 1, buffer.size(), pipe)) > 0;) {
            out.append(buffer.data(), n);
        }
        ::pclose(pipe); // a verb that takes no --help answers with its usage, as for any mistake
        return out;
    }

    /// The usage of one command; "" when the answer is another's, or the list of them all.
    std::string own(const std::string& verb, const std::string& sub) const {
        const std::string text = run(verb + sub + " --help");
        return text.find("usage: ulsp " + verb) == std::string::npos ? std::string() : text;
    }

    /// The lines of `ulsp --help` from `ulsp <verb>` to the next command.
    std::string section(const std::string& verb) {
        if (whole_.empty()) {
            whole_ = run("--help");
        }
        std::string out;
        bool inside = false;
        std::stringstream in(whole_);
        for (std::string line; std::getline(in, line);) {
            if (line.starts_with("  ulsp ")) {
                inside = line == "  ulsp " + verb || line.starts_with("  ulsp " + verb + " ");
            }
            if (inside) {
                out += line + "\n";
            }
        }
        return out;
    }

    ulsp::test::TempDir home_;
    std::string whole_;
    std::map<std::string, std::string> usages_;
};

bool names(const std::string& text, const std::string& word) {
    return std::regex_search(text, std::regex("(^|[^a-z-])" + word + "($|[^a-z-])"));
}

/// Verbs whose second word is a command of its own.
const std::set<std::string> groups{"cache", "daemon", "hook", "plugin", "service"};

TEST(DocCommands, EveryCommandAPageShowsExists) {
    Ulsp binary;
    std::set<std::string> verbs;
    std::size_t checked = 0;
    for (const auto& page : pages()) {
        for (const auto& c : commands_of(page, fs::relative(page, ULSP_REPO_ROOT).string())) {
            for (const auto& verb : c.verbs) {
                if (gone.contains(verb)) {
                    continue;
                }
                ++checked;
                verbs.insert(verb);
                const bool grouped = groups.contains(verb);
                const std::string first = grouped && !c.subs.empty() ? c.subs.front() : "";
                const std::string& usage = binary.usage(verb, first);
                EXPECT_FALSE(usage.empty())
                    << c.where << ": `" << c.text << "`: no command `" << verb << "`";
                for (const auto& sub : grouped ? c.subs : std::vector<std::string>()) {
                    EXPECT_TRUE(names(usage, sub)) << c.where << ": `" << c.text << "`: `" << verb
                                                   << "` has no `" << sub << "`";
                }
                for (const auto& flag : c.flags) {
                    EXPECT_TRUE(flag == "--help" || names(usage, flag))
                        << c.where << ": `" << c.text << "`: `" << verb << "` has no " << flag;
                }
            }
        }
    }
    EXPECT_GT(checked, 150U) << "the scan missed the pages";
    for (const auto* verb : {"init", "explore", "install", "update", "serve", "plugin"}) {
        EXPECT_TRUE(verbs.contains(verb)) << verb;
    }
}

TEST(DocCommands, ReadsSpansTablesAndShellBlocks) {
    std::vector<Command> found;
    commands_in("git diff | ulsp affected --diff - | xargs ctest", "x", found);
    commands_in("ulsp service install|uninstall [--dry-run]", "x", found);
    commands_in("npx -y @developerz.ai/ulsp@latest serve --mcp # over stdio", "x", found);
    commands_in("ulsp", "x", found);
    commands_in("cat ulsp serve", "x", found);
    commands_in("$ ulsp affected --git-range main..HEAD  # exit 2", "x", found);
    commands_in("ulsp plugin check <dir>    validate it, --strictly speaking", "x", found);
    ASSERT_EQ(found.size(), 4U);
    EXPECT_EQ(found[0].verbs, std::vector<std::string>{"affected"});
    EXPECT_EQ(found[0].flags, std::vector<std::string>{"--diff"});
    EXPECT_EQ(found[1].subs, (std::vector<std::string>{"install", "uninstall"}));
    EXPECT_EQ(found[1].flags, std::vector<std::string>{"--dry-run"});
    EXPECT_EQ(found[2].verbs, std::vector<std::string>{"serve"});
    EXPECT_EQ(found[2].flags, std::vector<std::string>{"--mcp"});
    EXPECT_EQ(found[3].subs, std::vector<std::string>{"check"});
    EXPECT_TRUE(found[3].flags.empty());
}

} // namespace
