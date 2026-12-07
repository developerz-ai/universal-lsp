// Cancellation and supersession for per-file work, two halves of one rule:
//   - `stop_token`: in-flight work for a file stops promptly when the file
//     changes or becomes interactively relevant (docs/engine/concurrency.md);
//   - generation: the committer drops any result whose generation is stale, so
//     correctness never depends on how promptly a job noticed its stop request.
#ifndef ULSP_ENGINE_CORE_CANCEL_HPP
#define ULSP_ENGINE_CORE_CANCEL_HPP

#include "engine/core/strong_id.hpp"

#include <cstdint>
#include <mutex>
#include <stop_token>
#include <unordered_map>

namespace ulsp::core {

using Generation = StrongId<struct GenerationTag, std::uint64_t>;

/// What a job for one file carries: whom it is for, which version of the file
/// it computes, and the token that says "stop, you are already stale".
struct JobTicket {
    FileId file;
    Generation generation;
    std::stop_token stop;
};

class FileGenerations {
public:
    /// A ticket for work on `file` at its current generation. Every ticket of
    /// one generation shares a stop source.
    JobTicket begin(FileId file);

    /// `file` changed, or became interactive: stop every in-flight job of its
    /// current generation and move to the next. Returns the new generation.
    Generation supersede(FileId file);

    Generation current(FileId file) const;

    /// The committer's check, made on the committer strand right before applying a result.
    bool is_current(const JobTicket& ticket) const;

private:
    struct Entry {
        Generation generation;
        std::stop_source stop;
    };

    Entry& entry(FileId file);

    mutable std::mutex mutex_;
    std::unordered_map<FileId, Entry> entries_;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_CANCEL_HPP
