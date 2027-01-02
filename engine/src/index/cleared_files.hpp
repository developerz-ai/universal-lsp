// The files that were parsed to find nothing in them that breaks when a name is changed
// (mutation_uses()), for who asks the same again. An answer that runs out of time says to, and
// without this each call would parse the same first files: what a scan keeps
// (engine/index/scan_progress.hpp), of a search that wants no list of places.
#ifndef ULSP_ENGINE_SRC_INDEX_CLEARED_FILES_HPP
#define ULSP_ENGINE_SRC_INDEX_CLEARED_FILES_HPP

#include "engine/core/hash.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/scan_progress.hpp"
#include "index/mutation_safety.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ulsp::indexer {

class ClearedFiles {
public:
    /// Keeps nothing without a NameScan::progress.
    ClearedFiles(const IndexSnapshot& snap, const NameScan& scan,
                 std::span<const MutationDefinition> definitions,
                 std::optional<std::string_view> destination)
        : progress_(scan.progress) {
        if (progress_ != nullptr) {
            question_ = {.root = scan.root,
                         .epoch = snap.status().epoch,
                         .nodes = core::hash128(asked(definitions, destination))};
            progress_->ask(question_);
        }
    }

    /// Whether nothing was found in `file` when it held `text`.
    bool has(std::uint32_t file, std::string_view text) const {
        return progress_ != nullptr &&
               progress_->of(question_, {.file = file}, core::hash128(text)).has_value();
    }

    /// `file` was searched to its end.
    void add(std::uint32_t file, std::string_view text) const {
        if (progress_ != nullptr) {
            progress_->add(question_, {.file = file}, {.text = core::hash128(text), .judged = {}});
        }
    }

private:
    /// What a file is searched for, but for what the index knows; no list of nodes reads so.
    static std::string asked(std::span<const MutationDefinition> definitions,
                             std::optional<std::string_view> destination) {
        std::string out = "mutation_uses";
        const auto add = [&](std::string_view part) {
            out.append(std::to_string(part.size())).append(":").append(part);
        };
        add(destination ? "renamed" : "deleted");
        add(destination.value_or(""));
        for (const MutationDefinition& each : definitions) {
            const auto text = core::hash128(each.text);
            add(each.path);
            add(std::to_string(text.low));
            add(std::to_string(text.high));
            add(std::to_string(each.def));
        }
        return out;
    }

    ScanProgress* progress_;
    ScanProgress::Question question_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_CLEARED_FILES_HPP
