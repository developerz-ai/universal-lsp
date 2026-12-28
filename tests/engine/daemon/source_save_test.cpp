#include "../core/hold.hpp"
#include "../core/temp_dir.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/null_watcher.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <memory>
#include <string>
#include <system_error>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;

class RetryGateWatcher final : public watch::Watcher {
public:
    RetryGateWatcher(const std::atomic<bool>& armed, test::Hold& retry)
        : armed_(armed), retry_(retry) {}

    watch::AddResult add_directory(std::string_view /*dir*/) override {
        return watch::AddResult::ok;
    }

    void poll(std::chrono::milliseconds /*timeout*/,
              std::vector<watch::WatchEvent>& /*out*/) override {
        if (armed_.load()) {
            retry_.pass();
        }
    }

private:
    const std::atomic<bool>& armed_;
    test::Hold& retry_;
};

TEST(SourceSave, InPlaceSaveWhileTheDaemonWorkerHoldsSource) {
    test::TempDir scratch;
    const auto root = scratch.path() / "repo";
    std::filesystem::create_directory(root);
    const auto file = root / "big.ts";
    std::string before = "export function beforeSave(): number { return 1; }\n";
    for (int i = 0; i < 2500; ++i) {
        before += "// padding, so the parser reads beyond the first mapped page\n";
    }
    std::string after = before;
    after.replace(0, after.find('\n'), "export function afterSave(): number { return 2; }");
    const auto rewrite = [&](std::string_view text) {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        if (!text.empty()) {
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
        }
        out.close();
        return out.good();
    };
    ASSERT_GT(before.size(), 64U * 1024U);
    ASSERT_TRUE(rewrite(before));

    test::Hold acquired;
    acquired.close();
    core::FakeClock clock;
    session::RegistryOptions options;
    options.host.registry = &analysis::parse::LanguageRegistry::builtin();
    options.host.clock = &clock;
    options.host.cache_env.xdg_cache_home = (scratch.path() / "cache").string();
    options.host.threads = 2;
    options.host.extract_fault = [&](const std::string& path) {
        if (path == "big.ts") {
            acquired.pass();
        }
    };
    session::WorkspaceRegistry registry(options);
    const session::Lease lease = registry.acquire(root);
    auto indexing =
        std::async(std::launch::async, [&] { return lease.host().prepare({}, {}, 60s); });
    const bool overlapping = acquired.holds();
    const bool truncated = overlapping && rewrite({});
    acquired.open();
    // Keep the original inode empty until the worker has used its acquired bytes.
    const auto read = indexing.get();
    ASSERT_TRUE(overlapping);
    ASSERT_TRUE(truncated);
    ASSERT_FALSE(read.timed_out);
    ASSERT_TRUE(read.snapshot);
    EXPECT_EQ(indexer::resolve_symbol(*read.snapshot, "beforeSave").size(), 1U);

    ASSERT_TRUE(rewrite(after));
    const auto final = lease.host().settle({}, 60s);
    ASSERT_FALSE(final.timed_out);
    ASSERT_TRUE(final.snapshot);
    EXPECT_EQ(final.snapshot->status().pending, 0U);
    EXPECT_EQ(indexer::resolve_symbol(*final.snapshot, "afterSave").size(), 1U);
    EXPECT_TRUE(indexer::resolve_symbol(*final.snapshot, "beforeSave").empty());
    const auto row = final.snapshot->file_index("big.ts");
    ASSERT_TRUE(row);
    EXPECT_EQ(final.snapshot->files()[*row]->content, core::hash128(after));
}

TEST(SourceSave, ASourceRetryGivesTheOnlyBulkSlotBackToAnotherLease) {
    test::TempDir scratch;
    const auto a = scratch.path() / "a";
    const auto b = scratch.path() / "b";
    // The single worker can take the larger job first if both are already queued.
    // Make the barrier file larger so it wins whether one or both jobs are queued.
    test::write_file(a / "0.ts", "export function first(): void {}\n// extraction barrier\n");
    test::write_file(a / "1.ts", "export function saving(): void {}\n");
    test::write_file(b / "other.ts", "export function other(): void {}\n");
    test::write_file(b / "another.ts", "export function another(): void {}\n");

    test::Hold extracting;
    test::Hold retry;
    std::atomic<bool> armed{false};
    extracting.close();
    retry.close();
    core::FakeClock clock;
    session::RegistryOptions options;
    options.host.registry = &analysis::parse::LanguageRegistry::builtin();
    options.host.clock = &clock;
    options.host.cache_env.xdg_cache_home = (scratch.path() / "cache").string();
    options.host.threads = 1;
    options.host.integrate_all_below = 1;
    options.concurrent_indexes = 1;
    options.host.watcher =
        [&](const std::filesystem::path& root) -> std::unique_ptr<watch::Watcher> {
        if (root.filename() == "a") {
            return std::make_unique<RetryGateWatcher>(armed, retry);
        }
        return std::make_unique<watch::NullWatcher>();
    };
    options.host.extract_fault = [&](const std::string& path) {
        if (path == "0.ts") {
            extracting.pass();
        }
    };
    session::WorkspaceRegistry registry(options);
    const auto slots = registry.options().host.slots;
    auto busy = slots->try_take();
    const auto first = registry.acquire(a);
    const auto second = registry.acquire(b);
    auto settling = std::async(std::launch::async, [&] { return first.host().settle({}, 60s); });
    const bool waiting = test::wait_until([&] { return slots->waiting() == 1; });
    busy.reset();
    const bool extracting_first = waiting && extracting.holds();
    std::error_code truncate_error;
    if (extracting_first) {
        std::filesystem::resize_file(a / "1.ts", 0, truncate_error);
        armed.store(true);
    }
    extracting.open();
    const bool retrying = extracting_first && retry.holds();
    const auto pending = first.host().status().files_pending;
    const auto other = retrying ? second.host().settle({}, 5s) : session::Answerable{};
    test::write_file(a / "1.ts", "export function finished(): void {}\n");
    retry.open();

    ASSERT_TRUE(retrying);
    ASSERT_FALSE(truncate_error) << truncate_error.message();
    EXPECT_EQ(pending, 1U);
    ASSERT_FALSE(other.timed_out);
    ASSERT_TRUE(other.snapshot);
    EXPECT_EQ(indexer::resolve_symbol(*other.snapshot, "other").size(), 1U);
    const auto final = settling.get();
    ASSERT_FALSE(final.timed_out);
    ASSERT_TRUE(final.snapshot);
    EXPECT_EQ(final.snapshot->status().pending, 0U);
    EXPECT_EQ(indexer::resolve_symbol(*final.snapshot, "finished").size(), 1U);
}

} // namespace
