#include "engine/cache/facts_parts.hpp"

#include "cache/checkpoint_dir.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

namespace ulsp::cache {

namespace fs = std::filesystem;

void FactsParts::add(std::shared_ptr<indexer::FileRecord> record, std::uint64_t source) {
    Batch full;
    {
        const std::scoped_lock lock(mutex_);
        const auto& facts = *record->extracted;
        if (refused_ || !seen_.insert(facts.key).second) {
            return;
        }
        waiting_bytes_ += facts.summary().unparsed ? 0 : source; // too large: nothing to lose
        waiting_.push_back(std::move(record));
        if (waiting_.size() < part_files && waiting_bytes_ < part_bytes) {
            return;
        }
        full = std::exchange(waiting_, {});
        waiting_bytes_ = 0;
    }
    write(full);
}

std::vector<FactsSegment> FactsParts::finish() {
    if (!refused_ && !waiting_.empty()) {
        write(std::exchange(waiting_, {}));
    }
    return std::exchange(written_, {});
}

void FactsParts::write(const Batch& records) {
    if (fault_) {
        fault_("part");
    }
    std::vector<const indexer::Extracted*> entries;
    entries.reserve(records.size());
    for (const auto& record : records) {
        entries.push_back(record->extracted.get());
    }
    try {
        EncodedSegment encoded = encode_segment(entries);
        const detail::WriterLock lock = detail::lock_writer(dir_);
        FactsSegment segment =
            store_segment(dir_, detail::next_sequence(dir_, 0), std::move(encoded), fault_);
        // Under the lock still: another writer's cleanup removes what no index names.
        auto record = records.begin();
        read_segment(dir_, segment.file, health_,
                     [&](std::shared_ptr<const indexer::Extracted> stored) {
                         (*record++)->extracted = std::move(stored);
                     });
        const std::scoped_lock guard(mutex_);
        written_.push_back(std::move(segment));
    } catch (const core::IoError& e) { // CacheRejected too: a disk that gives back other bytes
        bool first = false;
        {
            const std::scoped_lock guard(mutex_);
            first = !std::exchange(refused_, true);
            waiting_.clear();
        }
        if (first && problem_) {
            problem_("the facts extracted so far are not kept until the index is done: " +
                     e.problem());
        }
    }
}

std::vector<std::string> unnamed_segments(const fs::path& dir,
                                          std::span<const FactsSegment> named) {
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        std::string name = entry.path().filename().string();
        if (is_segment_name(name) &&
            std::ranges::find(named, name, &FactsSegment::file) == named.end()) {
            out.push_back(std::move(name));
        }
    }
    std::ranges::sort(out);
    return out;
}

FactsPart read_part(const fs::path& dir, const std::string& file) {
    FactsPart out;
    out.segment.file = file;
    out.segment.identity = core::identify(dir / file); // before it is read
    out.segment.bytes =
        read_segment(dir, file, {}, [&](std::shared_ptr<const indexer::Extracted> facts) {
            static_cast<void>(facts->full()); // throws CacheRejected, as the next lines do
            static_cast<void>(facts->doc_heads());
            static_cast<void>(facts->prose());
            out.segment.keys.push_back(facts->key);
            out.facts.push_back(std::move(facts));
        });
    return out;
}

} // namespace ulsp::cache
