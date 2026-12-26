// The files an index holds, as its owner last had them put there: by path, and their
// facts by content.
//
// The LiveIndex knows both, but it is the committer's: it may be restoring the code graph
// for seconds while the owner asks which of the changed files it holds. The owner asked
// for every commit and waited for each, so it can keep the answer itself.
#ifndef ULSP_ENGINE_INDEX_HELD_FILES_HPP
#define ULSP_ENGINE_INDEX_HELD_FILES_HPP

#include "engine/index/read_model.hpp"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::indexer {

/// The owner's thread changes it. Extraction jobs read `find` while the owner waits for
/// them, and at no other time.
class HeldFiles {
public:
    /// None.
    HeldFiles() : HeldFiles(std::make_shared<const ReadModel>()) {}

    /// Those of `model`.
    explicit HeldFiles(std::shared_ptr<const ReadModel> model);

    /// `next` is what a commit of these files made of the model held.
    void commit(std::shared_ptr<const ReadModel> next,
                const std::vector<std::shared_ptr<FileRecord>>& upserts,
                const std::vector<std::string>& removals);

    /// `same` holds the same files in another layout: the model held is let go.
    void relaid(std::shared_ptr<const ReadModel> same) { model_ = std::move(same); }

    bool holds(std::string_view path) const { return model_->file_index(path).has_value(); }

    /// The record of the file at `path`; null: not held.
    RecordPtr record(std::string_view path) const {
        const auto at = model_->file_index(path);
        return at ? model_->records()[*at] : nullptr;
    }

    std::span<const RecordPtr> records() const noexcept { return model_->records(); }

    /// Facts some file held has for `key`, else null.
    std::shared_ptr<const Extracted> find(const analysis::extract::FactsKey& key) const;

private:
    struct Entry {
        std::shared_ptr<const Extracted> extracted;
        std::size_t users = 0;
    };

    void track(const FileRecord& record);
    void untrack(std::string_view path);

    std::shared_ptr<const ReadModel> model_;
    std::unordered_map<analysis::extract::FactsKey, Entry, analysis::extract::FactsKeyHash> by_key_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_HELD_FILES_HPP
