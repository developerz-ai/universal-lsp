#include "index/file_now.hpp"

#include "index/file_tables.hpp"

#include <utility>

namespace ulsp::indexer {

using analysis::extract::kNone;

FileNow::FileNow(const IndexSnapshot& snap, const NameScan& scan, std::uint32_t file, FileText text)
    : snap_(snap), file_(file), text_(std::move(text)) {
    if (!text_.present()) {
        return;
    }
    const auto& record = *snap.files()[file];
    content_ = core::hash128(text_.view());
    if (content_ == record.content) {
        surface_ = &record.extracted->surface();
    } else if (text_.shown() && scan.buffer_facts) {
        facts_ = scan.buffer_facts(record.path, content_);
        surface_ = facts_.get();
        if (facts_) {
            const auto rows = rows_now(snap, file, *facts_);
            auto& defs = defs_.emplace();
            for (std::size_t d = 0; d < rows.size(); ++d) {
                if (rows[d] != kNoIndex) {
                    defs.try_emplace(rows[d], static_cast<std::uint32_t>(d));
                }
            }
        }
    }
}

const analysis::extract::FileFacts* FileNow::facts() {
    if (!facts_ && surface_ != nullptr) {
        facts_ = snap_.files()[file_]->extracted->full();
    }
    return facts_.get();
}

std::optional<analysis::extract::ProseMap> FileNow::prose() const {
    return surface_ != nullptr && !defs_ ? std::optional(snap_.files()[file_]->extracted->prose())
                                         : std::nullopt;
}

std::uint32_t FileNow::def_of(Row row) const {
    if (!defs_) {
        return snap_.row_def(row);
    }
    const auto at = defs_->find(row);
    return at == defs_->end() ? kNone : at->second;
}

} // namespace ulsp::indexer
