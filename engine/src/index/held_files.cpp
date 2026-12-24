#include "engine/index/held_files.hpp"

#include <utility>

namespace ulsp::indexer {

HeldFiles::HeldFiles(std::shared_ptr<const ReadModel> model) : model_(std::move(model)) {
    for (const auto& record : model_->records()) {
        track(*record);
    }
}

void HeldFiles::commit(std::shared_ptr<const ReadModel> next,
                       const std::vector<std::shared_ptr<FileRecord>>& upserts,
                       const std::vector<std::string>& removals) {
    for (const std::string& path : removals) {
        untrack(path);
    }
    for (const auto& record : upserts) {
        untrack(record->path);
        track(*record);
    }
    model_ = std::move(next);
}

void HeldFiles::track(const FileRecord& record) {
    if (record.is_config()) {
        return;
    }
    auto& entry = by_key_[record.extracted->key];
    if (entry.users++ == 0) {
        entry.extracted = record.extracted;
    }
}

void HeldFiles::untrack(std::string_view path) {
    const auto index = model_->file_index(path);
    if (!index || model_->records()[*index]->is_config()) {
        return;
    }
    const auto it = by_key_.find(model_->records()[*index]->extracted->key);
    if (it != by_key_.end() && --it->second.users == 0) {
        by_key_.erase(it);
    }
}

std::shared_ptr<const Extracted> HeldFiles::find(const analysis::extract::FactsKey& key) const {
    const auto it = by_key_.find(key);
    return it == by_key_.end() ? nullptr : it->second.extracted;
}

} // namespace ulsp::indexer
