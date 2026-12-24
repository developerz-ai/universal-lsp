// Golden: our gitignore against real git. Each fixtures/gitignore/<name>.case
// declares files and queries; <name>.expected is what `git check-ignore`
// answered, generated OFFLINE by scripts/fixtures/gitignore-golden.ts. This
// test never runs git (ADR 0003) — it materialises the case and compares.
//
// Case format:
//   === file <path>    following lines verbatim ("HOME/..." goes to the fake $HOME)
//   === bytes <path>   following lines are JSON strings, concatenated
//   === query          one path per line, trailing '/' = directory, '"' = JSON string
#include "../core/temp_dir.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/workspace/config.hpp"
#include "engine/workspace/gitignore.hpp"
#include "engine/workspace/walker.hpp"
#include "engine/workspace/worktree.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace;

struct GoldenCase {
    std::vector<std::pair<std::string, std::string>> files;
    std::vector<std::string> queries;
};

/// The subset of JSON string syntax the fixtures use.
std::string json_string(const std::string& line) {
    std::string out;
    for (std::size_t i = 1; i + 1 < line.size(); ++i) {
        if (line[i] != '\\') {
            out.push_back(line[i]);
            continue;
        }
        const char e = line[++i];
        if (e == 'n') {
            out.push_back('\n');
        } else if (e == 'r') {
            out.push_back('\r');
        } else if (e == 'u') {
            const auto cp = std::stoul(line.substr(i + 1, 4), nullptr, 16);
            i += 4;
            if (cp != 0xFEFF) {
                ADD_FAILURE() << "fixture uses an unsupported \\u escape: " << line;
            }
            out += "\xEF\xBB\xBF";
        } else {
            out.push_back(e);
        }
    }
    return out;
}

GoldenCase parse_case(const fs::path& file) {
    std::ifstream in(file);
    GoldenCase golden;
    std::string mode;
    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with("=== ")) {
            const std::size_t space = line.find(' ', 4);
            mode = line.substr(4, space == std::string::npos ? std::string::npos : space - 4);
            if (mode != "query") {
                golden.files.emplace_back(line.substr(space + 1), "");
            }
            continue;
        }
        if (mode == "file") {
            golden.files.back().second += line + "\n";
        } else if (mode == "bytes" && !line.empty()) {
            golden.files.back().second += json_string(line);
        } else if (mode == "query" && !line.empty()) {
            golden.queries.push_back(line.starts_with('"') ? json_string(line) : line);
        }
    }
    return golden;
}

std::map<std::string, bool> parse_expected(const fs::path& file) {
    std::ifstream in(file);
    std::map<std::string, bool> out;
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t space = line.find(' ');
        out.emplace(line.substr(space + 1), line.substr(0, space) == "ignored");
    }
    return out;
}

/// A file name Windows reads as a path: nothing to create, nothing to compare.
bool unrepresentable(const std::string& query) {
#if defined(_WIN32)
    return query.find('\\') != std::string::npos;
#else
    static_cast<void>(query);
    return false;
#endif
}

void write(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << content;
}

std::string parent_of(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

class Golden {
public:
    Golden(const fs::path& repo, const fs::path& home) : repo_(repo) {
        const auto layout = find_git_layout(repo);
        top_ = load_base_layers(tree_, layout.value(), GitEnv{home, {}});
    }

    /// The layer in effect for `dir` ("" or "a/b/"), reading .gitignore files on the way.
    const IgnoreLayer* layer_for(const std::string& dir) {
        if (const IgnoreLayer* known = tree_.layer_for_dir(dir)) {
            return known;
        }
        const IgnoreLayer* parent =
            dir.empty() ? top_ : layer_for(parent_of(dir.substr(0, dir.size() - 1)));
        const IgnoreLayer* layer = parent;
        std::ifstream in(repo_ / dir / ".gitignore", std::ios::binary);
        if (in) {
            std::stringstream text;
            text << in.rdbuf();
            layer = tree_.adopt(std::make_unique<IgnoreLayer>(
                IgnoreLayer{parent, IgnoreRules::parse(text.str(), dir)}));
        }
        tree_.set_dir(dir, layer);
        return layer;
    }

private:
    fs::path repo_;
    IgnoreTree tree_;
    const IgnoreLayer* top_ = nullptr;
};

TEST(EngineGitignoreGolden, MatchesGitCheckIgnoreOnEveryFixture) {
    const fs::path fixtures = ULSP_GITIGNORE_FIXTURES;
    std::vector<fs::path> cases;
    for (const auto& entry : fs::directory_iterator(fixtures)) {
        if (entry.path().extension() == ".case") {
            cases.push_back(entry.path());
        }
    }
    std::sort(cases.begin(), cases.end());
    ASSERT_GE(cases.size(), 10U) << "fixtures missing from " << fixtures;

    ulsp::core::BackgroundPool pool(2);
    std::size_t compared = 0;
    for (const fs::path& case_file : cases) {
        SCOPED_TRACE(case_file.filename().string());
        const GoldenCase golden = parse_case(case_file);
        const auto expected = parse_expected(fs::path(case_file).replace_extension(".expected"));
        ASSERT_EQ(expected.size(), golden.queries.size()) << "regenerate the .expected file";

        const ulsp::test::TempDir dir;
        const fs::path repo = dir.path() / "repo";
        const fs::path home = dir.path() / "home";
        fs::create_directories(repo / ".git" / "info");
        fs::create_directories(home);
        for (const auto& [path, content] : golden.files) {
            write(path.starts_with("HOME/") ? home / path.substr(5) : repo / path, content);
        }
        for (const std::string& query : golden.queries) {
            if (unrepresentable(query)) {
                continue;
            }
            if (query.ends_with('/')) {
                fs::create_directories(repo / query);
            } else if (!fs::exists(repo / query)) {
                write(repo / query, "");
            }
        }

        Golden matcher(repo, home);
        for (const std::string& query : golden.queries) {
            if (unrepresentable(query)) {
                continue;
            }
            const bool is_dir = query.ends_with('/');
            const std::string path = is_dir ? query.substr(0, query.size() - 1) : query;
            const bool ours = matcher.layer_for(parent_of(path))->ignored_path(path, is_dir);
            EXPECT_EQ(ours, expected.at(query)) << "query '" << query << "'";
            ++compared;
        }

        // The walk must agree: it prunes ignored directories instead of asking per path.
        // On a case-insensitive filesystem (Windows, default macOS) two queries that
        // differ only by case are one file on disk, so the walk can see only one of
        // them; the matcher above still checks both.
        const bool folds_case = [&] {
            write(repo / "CaseProbe", "");
            const bool folds = fs::exists(repo / "caseprobe");
            fs::remove(repo / "CaseProbe");
            return folds;
        }();
        const auto shares_a_file = [&](const std::string& query) {
            const auto lower = [](std::string text) {
                std::transform(text.begin(), text.end(), text.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return text;
            };
            return folds_case && std::any_of(golden.queries.begin(), golden.queries.end(),
                                             [&](const auto& other) {
                                                 return other != query &&
                                                        lower(other) == lower(query);
                                             });
        };
        const Config config;
        const TrackedFiles tracked;
        const auto layout = find_git_layout(repo);
        IgnoreTree tree;
        const IgnoreLayer* top = load_base_layers(tree, layout.value(), GitEnv{home, {}});
        const WalkResult walked = walk(WalkSpec{repo, "", {{"", top}}, &config, &tracked}, pool);
        for (const std::string& query : golden.queries) {
            if (unrepresentable(query) || shares_a_file(query)) {
                continue;
            }
            const bool is_dir = query.ends_with('/');
            const bool found =
                is_dir
                    ? std::find(walked.dirs.begin(), walked.dirs.end(), query) != walked.dirs.end()
                    : std::any_of(walked.files.begin(), walked.files.end(),
                                  [&](const WalkedFile& f) { return f.path == query; });
            EXPECT_EQ(found, !expected.at(query)) << "walk disagrees on '" << query << "'";
        }
    }
    EXPECT_GE(compared, 90U);
}

} // namespace
