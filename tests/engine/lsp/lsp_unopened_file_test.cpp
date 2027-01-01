// What a request makes of a file that the client did not open: it is read as the index would read
// it, a regular file and no larger than that takes. A workspace is somebody's clone, and what is in
// it holds no request and fills no memory.
#include "core/meddle_with_read.hpp"
#include "engine/workspace/defaults.hpp"
#include "lsp_navigation_fixture.hpp"

#include <atomic>
#include <mutex>
#include <string>
#include <utility>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ulsp::test {
namespace {

/// A source file one byte over the limit, with one function.
std::string over_the_limit() {
    std::string text = "export function parseConfig() {}\n";
    text.resize(workspace::max_index_bytes + 1, ' ');
    return text;
}

class LspUnopenedFile : public LspNavigation {
protected:
    Reply symbols(const std::string& relative) {
        return request("textDocument/documentSymbol",
                       R"({"textDocument":{"uri":")" + uri(relative) + R"("}})");
    }
};

TEST_F(LspUnopenedFile, IsReadFromTheDisk) {
    const Reply r = symbols("src/config.ts");
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_FALSE(r.result().elements().empty());
}

TEST_F(LspUnopenedFile, OverTheLimitOfTheIndexIsRefused) {
    spit(repo() / "src/huge.ts", over_the_limit());
    const Reply r = symbols("src/huge.ts");
    EXPECT_NE(r.error(), 0);
    EXPECT_NE(r.message().find("over the limit"), std::string::npos) << r.message();
}

/// Has the file of a test grow over the limit once the first of it was read. Other threads read
/// files too: whoever reads goes on only when it has grown.
class Grower {
public:
    explicit Grower(fs::path file) {
        file_ = std::move(file);
        grown_ = false;
        core::meddle_with_read = [] {
            const std::scoped_lock lock(mutex_);
            if (!grown_) {
                spit(file_, over_the_limit());
                grown_ = true;
            }
        };
    }

    ~Grower() { core::meddle_with_read = nullptr; }

    Grower(const Grower&) = delete;
    Grower& operator=(const Grower&) = delete;
    Grower(Grower&&) = delete;
    Grower& operator=(Grower&&) = delete;

    static bool grown() { return grown_; }

private:
    static inline std::mutex mutex_;
    static inline fs::path file_;
    static inline std::atomic<bool> grown_{false};
};

// The look at its size was before that. It is read again, for it was written meanwhile, and no
// limit held then.
TEST_F(LspUnopenedFile, ThatGrowsOverTheLimitWhileItIsReadIsRefused) {
    spit(repo() / "src/tide.ts", "export function low() {}\n");
    settle_index();
    const Grower grower(repo() / "src/tide.ts");
    const Reply r = symbols("src/tide.ts");
    EXPECT_TRUE(Grower::grown());
    EXPECT_NE(r.error(), 0);
}

// The index has it as it was; nobody has said that it is another by now.
TEST_F(LspUnopenedFile, ThatHasGrownOverTheLimitSinceItWasIndexedIsGone) {
    const auto parse_config = [&] { return request("textDocument/definition", at(main_, 4, 18)); };
    EXPECT_EQ(locations(parse_config()), (std::vector<Loc>{{"src/config.ts", 1, 16}}));
    spit(repo() / "src/config.ts", over_the_limit());
    const Reply r = parse_config();
    EXPECT_EQ(r.error(), 0) << r.message();
    EXPECT_TRUE(r.result().is_null() || r.result().elements().empty()) << dump(r);
}

TEST_F(LspUnopenedFile, DirectoriesAreNoText) {
    EXPECT_NE(symbols("src").error(), 0);
}

#if !defined(_WIN32)
/// A pipe that nobody writes to. Whoever waits for a writer is let go in the end, or a server that
/// does would hold the test's own end too.
class LspPipe : public LspUnopenedFile {
protected:
    void SetUp() override {
        LspUnopenedFile::SetUp();
        ASSERT_EQ(::mkfifo(pipe_.c_str(), 0600), 0);
    }

    void TearDown() override {
        const int writer = ::open(pipe_.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        EXPECT_GE(writer, 0);
        ::close(writer);
    }

    const fs::path pipe_ = repo() / "src/pipe.ts";
};

TEST_F(LspPipe, IsRefusedAndHoldsNoRequest) {
    const Reply r = symbols("src/pipe.ts");
    EXPECT_NE(r.error(), 0);
    EXPECT_NE(r.message().find("readable file"), std::string::npos) << r.message();
}
#endif

} // namespace
} // namespace ulsp::test
