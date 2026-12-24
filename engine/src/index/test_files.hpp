// Which files of the workspace are tests, by where they are and by what stands in them.
#ifndef ULSP_ENGINE_SRC_INDEX_TEST_FILES_HPP
#define ULSP_ENGINE_SRC_INDEX_TEST_FILES_HPP

#include "analysis/index/symbol_table.hpp"
#include "engine/index/index_snapshot.hpp"

#include <algorithm>
#include <cstdint>

namespace ulsp::indexer {

class TestFiles {
public:
    explicit TestFiles(const IndexSnapshot& snap) : snap_(snap) {}

    /// `tests/`, `_test.go`: a test, or what helps one.
    bool by_path(std::uint32_t file) const {
        return (analysis::index::path_flags(snap_.files()[file]->path) &
                analysis::index::symbol_flags::test) != 0;
    }

    /// Whether `fn` holds for a test in the file: its node, or kNoIndex where nothing says
    /// which definition it is (`it("reads", () => ...)`).
    template <class Fn>
    bool any(std::uint32_t file, const Fn& fn) const {
        const auto& record = *snap_.files()[file];
        if (record.is_config()) {
            return false;
        }
        const auto& tests = record.extracted->surface().tests;
        return std::ranges::any_of(tests.def, [&](std::uint32_t def) {
            return fn(def == analysis::extract::kNone
                          ? kNoIndex
                          : snap_.row_node(snap_.rows_of_file(file)[def]));
        });
    }

    /// Whether a test stands in it: Rust's `mod tests`, whatever its path says.
    bool has(std::uint32_t file) const {
        return any(file, [](std::uint32_t) { return true; });
    }

    bool either(std::uint32_t file) const { return by_path(file) || has(file); }

private:
    const IndexSnapshot& snap_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_TEST_FILES_HPP
