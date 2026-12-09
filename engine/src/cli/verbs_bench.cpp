// `ulsp bench [path]` (plan 101 slice 14): what this machine does on this
// repository — a cold index, a no-op sync, a warm open, and the median of a
// few answers — in a throwaway cache, so the user's own index is never
// touched. The numbers docs/engine/performance.md states, measurable by users.
#include "cli/verbs.hpp"
#include "engine/index/queries.hpp"
#include "engine/mcp/code_tools.hpp"

#include <algorithm>
#include <cmath>
#include <random>
#include <system_error>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

/// A scratch cache directory, removed with everything in it on scope exit.
class ScratchCache {
public:
    ScratchCache() {
        std::random_device seed;
        path_ = fs::temp_directory_path() / ("ulsp-bench-" + std::to_string(seed()));
        fs::create_directories(path_);
    }

    ~ScratchCache() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }

    ScratchCache(const ScratchCache&) = delete;
    ScratchCache& operator=(const ScratchCache&) = delete;
    ScratchCache(ScratchCache&&) = delete;
    ScratchCache& operator=(ScratchCache&&) = delete;

    const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

double ms(Clock::duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
}

std::string fixed(double v) {
    const long long tenths = std::llround(v * 10.0);
    return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10);
}

} // namespace

Answer verb_bench(Session& s) {
    const std::size_t runs = s.args().number("--runs", 5);
    const auto& clock = s.env().clock;
    const ScratchCache cache;
    indexer::IndexOptions o;
    o.registry = &analysis::parse::LanguageRegistry::builtin();
    o.pool = &s.pool();
    o.clock = &clock;
    o.cache_dir = cache.path();
    o.auto_base = false;
    std::vector<std::pair<std::string, double>> rows;
    const auto timed = [&](const std::string& name, auto&& fn) {
        const auto start = clock.now();
        fn();
        rows.emplace_back(name, ms(clock.now() - start));
    };
    std::size_t files = 0;
    std::size_t symbols = 0;
    timed("cold index (walk, parse, resolve, checkpoint)", [&] {
        indexer::WorkspaceIndex index(s.root(), o);
        const auto report = index.settle();
        static_cast<void>(index.checkpoint());
        files = report.snapshot->files().size();
        symbols = report.snapshot->symbol_count();
    });
    std::unique_ptr<indexer::WorkspaceIndex> warm;
    timed("warm open (checkpoint, no walk)", [&] {
        warm = std::make_unique<indexer::WorkspaceIndex>(s.root(), o);
        warm->load_answers();
    });
    timed("no-op sync (walk, nothing changed)", [&] { static_cast<void>(warm->settle()); });
    const auto snap = warm->snapshot();
    std::string probe = "main";
    if (snap->symbol_count() != 0) {
        for (analysis::index::Row r = 0; r < snap->symbols().size(); ++r) {
            if (snap->symbols().live(r)) {
                probe = std::string(snap->symbols().name(r));
                break;
            }
        }
    }
    const auto median = [&](const std::string& name, auto&& fn) {
        std::vector<double> samples;
        for (std::size_t i = 0; i < runs; ++i) {
            const auto start = clock.now();
            fn();
            samples.push_back(ms(clock.now() - start));
        }
        std::sort(samples.begin(), samples.end());
        rows.emplace_back(name + " (median of " + std::to_string(runs) + ")",
                          samples[samples.size() / 2]);
    };
    median("search `" + probe + "`", [&] { static_cast<void>(indexer::search(*snap, probe, 20)); });
    median("explore `" + probe + "`", [&] {
        const mcp::ToolEnv env{snap,    s.root(), mcp::Deadline(clock, mcp::default_deadline),
                               nullptr, nullptr,  {}};
        mcp::ExploreParams p;
        p.query = probe;
        static_cast<void>(mcp::explore(env, p));
    });
    auto& d = s.doc();
    const auto list = d.array();
    std::string text;
    for (const auto& [name, value] : rows) {
        text += fixed(value) + " ms\t" + name + "\n";
        const auto item = d.object();
        d.set(item, "phase", d.string(name));
        d.set(item, "ms", d.number(value));
        d.push(list, item);
    }
    d.set(s.data(), "phases", list);
    d.set(s.data(), "files", d.integer(static_cast<std::int64_t>(files)));
    d.set(s.data(), "symbols", d.integer(static_cast<std::int64_t>(symbols)));
    Answer a;
    a.summary = "bench " + s.root().string() + ": " + std::to_string(files) + " files, " +
                std::to_string(symbols) + " symbols (throwaway cache; your index is untouched)";
    a.text = text + a.summary + "\n";
    return a;
}

} // namespace ulsp::cli
