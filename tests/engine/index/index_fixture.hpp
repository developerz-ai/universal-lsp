// A real workspace on disk for the indexer suites: the polyglot fixture copied
// into a scratch directory (so tests may edit it), a scratch cache directory,
// a real pool and clock. Fake nothing that is cheap to run for real.
#ifndef ULSP_TESTS_ENGINE_INDEX_INDEX_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_INDEX_INDEX_FIXTURE_HPP

#include "../core/temp_dir.hpp"
#include "engine/core/clock.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/workspace_index.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

namespace ulsp::test {

namespace fs = std::filesystem;

inline void copy_tree(const fs::path& from, const fs::path& to) {
    fs::create_directories(to);
    fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing);
}

inline std::string slurp(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// `git diff -U0` after line `line` of `path`, below `root`, became what it is.
inline std::string line_diff(const fs::path& root, const std::string& path, int line) {
    std::istringstream text(slurp(root / path));
    std::string now;
    for (int at = 0; at < line; ++at) {
        std::getline(text, now);
    }
    const auto n = std::to_string(line);
    return "--- a/" + path + "\n+++ b/" + path + "\n@@ -" + n + " +" + n + " @@\n-was\n+" + now +
           "\n";
}

/// The system's, and `pass` lets time go by at once. A file changed in the seconds before it
/// is indexed is one whose stat proves nothing (FileTable), and no program can make its change
/// time older: `clock_.pass(1h)` makes the files of a test as old as those of a checkout.
class PassingClock final : public core::Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        return system_.now() + passed();
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        return system_.wall_now() +
               std::chrono::duration_cast<std::chrono::system_clock::duration>(passed());
    }

    void pass(std::chrono::nanoseconds time) noexcept { passed_ns_ += time.count(); }

private:
    std::chrono::nanoseconds passed() const noexcept {
        return std::chrono::nanoseconds{passed_ns_.load()};
    }

    core::SystemClock system_;
    std::atomic<std::chrono::nanoseconds::rep> passed_ns_{0};
};

class IndexFixture : public testing::Test {
protected:
    IndexFixture() {
        copy_tree(ULSP_POLYGLOT_FIXTURE, repo());
        fs::create_directories(cache());
    }

    fs::path repo() const { return scratch_.path() / "repo"; }

    fs::path cache() const { return scratch_.path() / "cache"; }

    indexer::IndexOptions options(const fs::path& cache_dir) {
        indexer::IndexOptions o;
        o.registry = registry_;
        o.pool = &pool_;
        o.clock = &clock_;
        o.cache_dir = cache_dir;
        o.auto_base = false;
        return o;
    }

    indexer::IndexOptions options() { return options(cache()); }

    std::unique_ptr<indexer::WorkspaceIndex> open(indexer::IndexOptions o) {
        return std::make_unique<indexer::WorkspaceIndex>(repo(), std::move(o));
    }

    std::unique_ptr<indexer::WorkspaceIndex> open() { return open(options()); }

    /// Every edge of the snapshot, one line each, sorted: the answer
    /// equivalence tests compare (node ids differ between builds; these do not).
    static std::string edges(const indexer::IndexSnapshot& snap) {
        std::vector<std::string> lines;
        const auto& g = snap.graph();
        for (std::uint32_t n = 0; n < g.size(); ++n) {
            if (!g.live(n)) {
                continue;
            }
            for (const auto& e : g.out(n)) {
                const auto a = indexer::view(snap, n);
                const auto b = indexer::view(snap, e.node);
                lines.push_back(a.path + ":" + a.name + " -" +
                                std::string(analysis::graph::to_string(e.kind)) + "-> " + b.path +
                                ":" + b.name);
            }
        }
        std::sort(lines.begin(), lines.end());
        std::string out;
        for (const auto& l : lines) {
            out += l + "\n";
        }
        return out;
    }

    static std::string symbols(const indexer::IndexSnapshot& snap) {
        std::vector<std::string> lines;
        const auto& t = snap.symbols();
        analysis::index::DocReader docs(t);
        for (analysis::index::Row r = 0; r < t.size(); ++r) {
            if (!t.live(r)) {
                continue;
            }
            lines.push_back(std::string(t.path(r)) + ":" + std::to_string(t.start_line[r] + 1) +
                            " " + std::string(t.qualified_name(r)) + " " +
                            indexer::symbol_handle(snap, r) + " doc=" + std::string(docs.of(r)));
        }
        std::sort(lines.begin(), lines.end());
        std::string out;
        for (const auto& l : lines) {
            out += l + "\n";
        }
        return out;
    }

    std::shared_ptr<const analysis::parse::LanguageRegistry> registry_ =
        analysis::parse::borrowed(analysis::parse::LanguageRegistry::builtin());
    PassingClock clock_;
    TempDir scratch_;
    core::BackgroundPool pool_{2};
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_INDEX_INDEX_FIXTURE_HPP
