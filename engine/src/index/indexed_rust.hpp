// What the `use`s and paths in the Rust files of an index lead to
// (analysis/resolve/rust_taken.hpp), kept for all who ask of one version of it: a rename asks of
// each file that imports from one, and that one is read once.
#ifndef ULSP_ENGINE_SRC_INDEX_INDEXED_RUST_HPP
#define ULSP_ENGINE_SRC_INDEX_INDEXED_RUST_HPP

#include "analysis/resolve/rust_taken.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>

namespace ulsp::indexer {

/// Thread-safe. It is given the snapshot that asks and keeps none, as IndexLayout does: whichever
/// asks has the same files.
class IndexedRust {
public:
    /// The answers it keeps before it begins anew: a hub of a thousand modules has one for each of
    /// them and each name that is asked of it.
    static constexpr std::size_t most_kept = std::size_t{1} << 15;

    IndexedRust();
    /// Of an index whose file `own` holds something else by now: `facts`, which has to outlive it.
    IndexedRust(std::uint32_t own, const analysis::extract::FileFacts& facts);
    ~IndexedRust();
    IndexedRust(const IndexedRust&) = delete;
    IndexedRust& operator=(const IndexedRust&) = delete;
    IndexedRust(IndexedRust&&) = delete;
    IndexedRust& operator=(IndexedRust&&) = delete;

    /// RustLinks::taken(), bound() and reached().
    analysis::resolve::RustTaken taken(const IndexSnapshot& snap, std::uint32_t file,
                                       std::uint32_t row, std::string_view name,
                                       std::optional<std::uint32_t> place = std::nullopt);
    analysis::resolve::RustTaken bound(const IndexSnapshot& snap, std::uint32_t file,
                                       std::uint32_t row, std::string_view name);
    analysis::resolve::RustTaken reached(const IndexSnapshot& snap, std::uint32_t file,
                                         std::uint32_t module, std::uint32_t at,
                                         std::string_view path);
    std::uint16_t edition(const IndexSnapshot& snap, std::uint32_t file);

private:
    class Files;

    template <class Question>
    auto ask(const IndexSnapshot& snap, const Question& question);

    std::mutex mutex_;
    std::unique_ptr<Files> files_;
    std::unique_ptr<analysis::resolve::RustLinks> links_; // of `files_`
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_INDEXED_RUST_HPP
