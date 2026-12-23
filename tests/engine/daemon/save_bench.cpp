// What one save costs a daemon, phase by phase, through the WorkspaceHost a
// client talks to: the first save after a load, body-only saves, saves that
// rename an exported symbol, the search after a save, a save when a checkpoint
// is due. engine_settle_bench times WorkspaceIndex alone and prepares it first,
// so it sees none of what a host adds around it. Not a ctest. From an optimised
// build, on a scratch copy of a repository already indexed (the bench WRITES to
// the two files):
//
//   engine_save_bench <root> <body file> <export file> <exported name> [saves]
//
// CPU is the whole process's: it holds on a machine that runs other work,
// where the wall time says little. What the host does behind an answer is a phase of
// its own ("behind it: ..."), over once the process has rested for two seconds.
#include "engine/core/thread_time.hpp"
#include "engine/session/workspace_host.hpp"
#include "repo_fixture.hpp"

#include <sys/resource.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

/// The system's clock, which the bench may set forward: a checkpoint falls due.
class ShiftedClock final : public core::Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        return std::chrono::steady_clock::now() + shift_.load();
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        return std::chrono::system_clock::now();
    }

    void advance(std::chrono::steady_clock::duration by) { shift_ = shift_.load() + by; }

private:
    std::atomic<std::chrono::steady_clock::duration> shift_{std::chrono::steady_clock::duration{0}};
};

double cpu_ms() {
    rusage use{};
    ::getrusage(RUSAGE_SELF, &use);
    const auto ms = [](const timeval& t) {
        return static_cast<double>(t.tv_sec) * 1e3 + static_cast<double>(t.tv_usec) / 1e3;
    };
    return ms(use.ru_utime) + ms(use.ru_stime);
}

std::string slurp(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void spit(const fs::path& file, const std::string& text) {
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}

struct Cost {
    double wall = 0;
    double cpu = 0;
};

/// Runs `work` `times` times; prints the median and the worst of each clock.
void phase(const char* name, int times, const std::function<void(int)>& work) {
    std::vector<Cost> costs;
    for (int i = 0; i < times; ++i) {
        const double cpu = cpu_ms();
        const auto wall = std::chrono::steady_clock::now();
        work(i);
        costs.push_back(
            {std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - wall)
                 .count(),
             cpu_ms() - cpu});
    }
    const auto at = [&](double Cost::*clock, std::size_t i) {
        std::ranges::sort(costs, {}, clock);
        return costs[i].*clock;
    };
    const std::size_t mid = costs.size() / 2;
    const std::size_t last = costs.size() - 1;
    std::printf("%-34s cpu %9.1f ms (max %9.1f)   wall %9.1f ms (max %9.1f)\n", name,
                at(&Cost::cpu, mid), at(&Cost::cpu, last), at(&Cost::wall, mid),
                at(&Cost::wall, last));
    std::fflush(stdout);
}

/// Until the process has used next to no CPU for two seconds. This thread is not counted:
/// on an idle machine, whose cores are slow, what it uses to ask is more than next to none.
void rest() {
    auto since = std::chrono::steady_clock::now();
    const auto others = [] {
        return cpu_ms() -
               std::chrono::duration<double, std::milli>(core::thread_cpu_time()).count();
    };
    double used = others();
    const bool rested = test::wait_until(
        [&] {
            const auto now = std::chrono::steady_clock::now();
            if (others() - used > 20) {
                since = now;
                used = others();
            }
            return now - since > 2s;
        },
        30min);
    if (!rested) {
        std::fprintf(stderr, "the host never came to rest\n");
    }
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    for (std::size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) {
        text.replace(at, from.size(), to);
    }
    return text;
}

} // namespace

int main(int argc, char** argv) {
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    if (args.size() < 5) {
        std::cerr << "usage: engine_save_bench <root> <body file> <export file> <exported name> "
                     "[saves]\n";
        return 2;
    }
    const fs::path root = fs::canonical(args[1]);
    const fs::path body = root / args[2];
    const fs::path exporting = root / args[3];
    const std::string name = args[4];
    const int saves = args.size() > 5 ? std::stoi(args[5]) : 10;

    ShiftedClock clock;
    session::HostOptions options;
    options.clock = &clock;
    options.cache_env = cache::cache_env_from_environment();
    session::WorkspaceHost host(root, options);
    const auto settle = [&] {
        const auto answer = host.settle({}, 10min);
        if (answer.timed_out || answer.snapshot->status().pending != 0) {
            std::fprintf(stderr, "a settle did not finish\n");
        }
        return answer.snapshot;
    };

    phase("load, answer", 1, [&](int) { host.prepare({}, {}, 10min); });
    phase("behind it: going live", 1, [&](int) { rest(); });
    phase("first settle, nothing changed", 1, [&](int) { settle(); });
    std::printf("%zu files, %zu symbols\n", host.latest()->files().size(),
                host.latest()->symbol_count());

    const std::string body_text = slurp(body);
    const std::string export_text = slurp(exporting);
    const auto with_body = [&](int i) {
        const std::string n = std::to_string(i);
        spit(body, "// " + n + "\n" + body_text +
                       "\nexport function ulspBenchBody(a: number): number {\n  return a + " + n +
                       " + Number(a" + (i % 2 == 0 ? "" : ", String(a)") + ");\n}\n");
    };
    phase("first save after the load", 1, [&](int) {
        with_body(0);
        settle();
    });
    phase("body-only save", saves, [&](int i) {
        with_body(i + 1);
        settle();
    });
    phase("search after that save", 1, [&](int) { host.latest()->search().search("parse"); });
    phase("the same search again", 1, [&](int) { host.latest()->search().search("parse"); });
    phase("save that renames an export", saves, [&](int i) {
        spit(exporting, i % 2 == 0 ? replaced(export_text, name, name + "Renamed") : export_text);
        settle();
    });
    phase("save that adds a file", saves, [&](int i) {
        const fs::path added = body.parent_path() / "ulspBenchAdded.ts";
        if (i % 2 == 0) {
            spit(added, "export function ulspBenchAdded(): number {\n  return 1;\n}\n");
        } else {
            fs::remove(added);
        }
        settle();
    });
    rest();
    phase("save with a checkpoint due", 1, [&](int) {
        clock.advance(6min);
        with_body(1000);
        settle();
    });
    phase("behind it: the checkpoint", 1, [&](int) { rest(); });
    clock.advance(6min);
    with_body(1001);
    settle();
    phase("saves while it checkpoints", saves, [&](int i) {
        with_body(1002 + i);
        settle();
    });
    fs::remove(body.parent_path() / "ulspBenchAdded.ts");
    spit(body, body_text);
    spit(exporting, export_text);
    settle();
    return 0;
}
