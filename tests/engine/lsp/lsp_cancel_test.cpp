// $/cancelRequest reaches the job: a request cancelled while it runs sees its
// stop token fire and answers RequestCancelled (-32800); one cancelled while
// queued never starts. The handler is held at its start by the backend's test
// seam until the cancel lands — no timing involved.
#include "lsp_fixture.hpp"

#include <atomic>
#include <future>

namespace ulsp::test {
namespace {

class LspCancel : public LspFixture {
protected:
    void SetUp() override {
        on_request_ = [this](std::string_view method, const std::stop_token& stop) {
            if (method != held_) {
                return;
            }
            started_.set_value();
            std::mutex mutex;
            std::condition_variable_any cv;
            std::unique_lock lock(mutex);
            cv.wait_for(lock, stop, wait_limit, [] { return false; });
            saw_stop_ = stop.stop_requested();
        };
    }

    std::string held_;
    std::promise<void> started_;
    std::atomic<bool> saw_stop_{false};
};

TEST_F(LspCancel, ARunningWorkspaceRequestStops) {
    held_ = "workspace/symbol";
    start();
    const std::int64_t id = send("workspace/symbol", R"({"query":"parse"})");
    ASSERT_EQ(started_.get_future().wait_for(wait_limit), std::future_status::ready);
    notify("$/cancelRequest", R"({"id":)" + std::to_string(id) + "}");
    const Reply r = await(id);
    EXPECT_EQ(r.error(), -32800) << r.message();
    EXPECT_TRUE(saw_stop_.load());
}

TEST_F(LspCancel, ARunningDocumentRequestStopsAndTheLaneMovesOn) {
    held_ = "textDocument/hover";
    start();
    const auto u = uri("src/main.ts");
    open(u, slurp(repo() / "src/main.ts"), "typescript");
    const std::int64_t id = send("textDocument/hover", at(u, 4, 18));
    ASSERT_EQ(started_.get_future().wait_for(wait_limit), std::future_status::ready);
    // Queued behind it on the same document lane, then cancelled before it starts.
    const std::int64_t queued = send("textDocument/definition", at(u, 4, 18));
    notify("$/cancelRequest", R"({"id":)" + std::to_string(queued) + "}");
    notify("$/cancelRequest", R"({"id":)" + std::to_string(id) + "}");
    EXPECT_EQ(await(id).error(), -32800);
    EXPECT_EQ(await(queued).error(), -32800);
    EXPECT_TRUE(saw_stop_.load());
    // The lane is free again: the next request answers.
    held_.clear();
    EXPECT_EQ(request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + u + R"("}})")
                  .error(),
              0);
}

} // namespace
} // namespace ulsp::test
