// Single save -> settled, in-process, the way a daemon sees it: a live index
// on a native watcher, one file rewritten, `settle()` timed until the new
// snapshot is published. Not a ctest — timing in a debug or sanitizer build
// means nothing. From an optimised build, on a scratch copy of a corpus (the
// bench WRITES to <file>):
//
//   engine_settle_bench <root> <file relative to root> [iterations]
#include "engine/index/workspace_index.hpp"
#include "engine/watch/watcher.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

double ms(Clock::duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
}

/// A /proc/self/status field in KB: VmRSS (all resident) or RssAnon (heap,
/// not the mapped cache files the kernel can drop).
long status_kb(std::string_view field = "VmRSS:") {
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.starts_with(field)) {
            return std::stol(line.substr(field.size()));
        }
    }
    return -1;
}

long rss_kb() {
    return status_kb();
}

/// A line comment in `file`'s language, so an edit stays a comment-only save
/// (a `//` in Python would time error recovery instead).
std::string_view comment_for(const std::filesystem::path& file) {
    const auto ext = file.extension().string();
    for (const auto* hash : {".py", ".rb", ".sh", ".yaml", ".yml", ".toml", ".pl", ".r", ".ex"}) {
        if (ext == hash) {
            return "#";
        }
    }
    return ext == ".lua" || ext == ".sql" || ext == ".hs" ? "--" : "//";
}

/// Lines of the source files the index parsed (not configs, not files skipped
/// as too large, minified or binary): the "LOC" of the per-1M-LOC targets.
std::uint64_t indexed_lines(const std::filesystem::path& root,
                            const ulsp::indexer::IndexSnapshot& snap) {
    std::uint64_t lines = 0;
    for (const auto& record : snap.files()) {
        if (record->is_config() || record->extracted->summary().unparsed) {
            continue;
        }
        std::ifstream in(root / record->path, std::ios::binary);
        lines += static_cast<std::uint64_t>(
            std::count(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>(), '\n'));
    }
    return lines;
}

} // namespace

int main(int argc, char** argv) {
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    if (args.size() < 3) {
        std::cerr << "usage: engine_settle_bench <root> <file> [iterations]\n";
        return 2;
    }
    const std::filesystem::path root = args[1];
    const std::filesystem::path file = root / args[2];
    const int iterations = args.size() > 3 ? std::stoi(args[3]) : 20;
    if (iterations < 1) {
        std::cerr << "iterations is " << iterations << ", not a whole number above 0\n";
        return 2;
    }

    ulsp::core::SystemClock clock;
    ulsp::core::BackgroundPool pool(ulsp::core::default_thread_count());
    const auto options = [&] {
        ulsp::indexer::IndexOptions o;
        o.registry =
            ulsp::analysis::parse::borrowed(ulsp::analysis::parse::LanguageRegistry::builtin());
        o.pool = &pool;
        o.clock = &clock;
        o.watcher = [](const std::filesystem::path& r) {
            return ulsp::watch::make_native_watcher(r);
        };
        o.cache_env = ulsp::cache::cache_env_from_environment();
        o.cache_dir = ulsp::cache::cache_dir_for(root, o.cache_env);
        return o;
    };

    // The median of several: an open takes about a millisecond, and one of them measured
    // the scheduler of a shared runner as often as it did the open.
    std::vector<double> opens;
    for (int i = 0; i < 15; ++i) {
        const auto start = Clock::now();
        ulsp::indexer::WorkspaceIndex opened(root, options());
        opened.load_answers();
        opens.push_back(ms(Clock::now() - start));
    }
    std::nth_element(opens.begin(), opens.begin() + 7, opens.end());
    const double warm_open = opens[7];

    ulsp::indexer::WorkspaceIndex index(root, options());
    index.load_answers();
    const auto t_loaded = Clock::now();
    const long answers_anon = status_kb("RssAnon:");
    // A daemon restores the committer in the background while it answers.
    index.prepare_live().wait();
    const auto t_ready = Clock::now();
    const auto first = index.settle();
    const auto t_warm = Clock::now();
    const long live_anon = status_kb("RssAnon:");
    const auto loc = indexed_lines(root, *first.snapshot);
    const double mloc = std::max(static_cast<double>(loc) / 1e6, 1e-6);
    std::printf("warm open+load %.1f ms (anon %ld KB), committer restored %.1f ms (background), "
                "first settle %.1f ms (changed %zu), %zu symbols, RSS %ld KB, anon %ld KB\n",
                warm_open, answers_anon, ms(t_ready - t_loaded), ms(t_warm - t_ready),
                first.changed, first.snapshot->symbol_count(), rss_kb(), live_anon);

    std::ifstream in(file, std::ios::binary);
    std::ostringstream original;
    original << in.rdbuf();
    std::vector<double> samples;
    int missed = 0;
    for (int i = 0; i < iterations; ++i) {
        std::ofstream(file, std::ios::binary | std::ios::trunc)
            << original.str() << "\n"
            << comment_for(file) << " bench edit " << i << "\n";
        const auto start = Clock::now();
        const auto report = index.settle();
        samples.push_back(ms(Clock::now() - start));
        if (report.changed != 1) {
            std::fprintf(stderr, "iteration %d integrated %zu files, expected 1\n", i,
                         report.changed);
            ++missed;
        }
    }
    std::ofstream(file, std::ios::binary | std::ios::trunc) << original.str();
    index.settle();
    if (missed != 0) { // the time of a settle that did not take in the save says nothing
        std::fprintf(stderr, "%d of %d saves were not settled as one file\n", missed, iterations);
        return 1;
    }
    std::sort(samples.begin(), samples.end());
    const auto pct = [&](double p) {
        return samples[std::min(samples.size() - 1,
                                static_cast<std::size_t>(p * static_cast<double>(samples.size())))];
    };
    std::printf("single save -> settled: p50 %.1f ms, p99 %.1f ms over %d saves; RSS %ld KB\n",
                pct(0.5), pct(0.99), iterations, rss_kb());
    // One machine-readable line for bench/index_bench.ts (scripts/perf/gate.ts).
    std::printf("json {\"warm_open_ms\":%.2f,\"answers_anon_mb\":%.1f,\"restore_ms\":%.1f,"
                "\"live_anon_mb\":%.1f,\"settle_p50_ms\":%.2f,\"settle_p99_ms\":%.2f,"
                "\"after_saves_anon_mb\":%.1f,\"indexed_kloc\":%.1f,"
                "\"live_anon_mb_per_mloc\":%.1f}\n",
                warm_open, static_cast<double>(answers_anon) / 1024.0, ms(t_ready - t_loaded),
                static_cast<double>(live_anon) / 1024.0, pct(0.5), pct(0.99),
                static_cast<double>(status_kb("RssAnon:")) / 1024.0, static_cast<double>(loc) / 1e3,
                static_cast<double>(live_anon) / 1024.0 / mloc);
    return 0;
}
