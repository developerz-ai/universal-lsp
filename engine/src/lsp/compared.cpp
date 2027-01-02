#include "lsp/compared.hpp"

#include "lsp/documents.hpp"
#include "lsp/navigation.hpp"

#include <algorithm>
#include <memory>
#include <stop_token>
#include <utility>

namespace ulsp::lsp::detail {

using analysis::extract::FileFacts;

Compared::Compared(indexer::RecordPtr record, const FileFacts& buffer)
    : record_(std::move(record)), buffer_(buffer), before_(record_->extracted->facts()),
      now_(buffer, [this](std::uint32_t def) { return ordinal_before(def); }) {
    const FileFacts& indexed = record_->extracted->facts();
    const WrittenNames used = names_used(indexed);
    WrittenNames known;
    for (const auto def : indexed.defs.qualified_name) {
        known.insert(indexed.str(def));
    }
    const Said before = said_by(indexed, used, known);
    const Said now = said_by(buffer, used, known);
    same_names_ = before.of_names == now.of_names && std::ranges::includes(now.whole, before.whole);
}

const Compared::Alike* Compared::as(std::uint32_t ref) const {
    return same_names_ && now_.tells(ref) ? written_as(ref) : nullptr;
}

const Compared::Alike* Compared::written_as(std::uint32_t ref) const {
    const Named& those = named(buffer_.written(ref));
    const auto known = those.as.find(ref);
    return known == those.as.end() ? nullptr : known->second;
}

const Compared::Named& Compared::named(std::string_view name) const {
    const std::scoped_lock lock(mutex_);
    const auto [known, fresh] = named_.try_emplace(name);
    Named& out = known->second;
    if (fresh) {
        const auto& refs = record_->extracted->facts().refs;
        before_.each(name, [&](std::uint32_t ref, const std::string& look) {
            out.looks[look].push_back(refs.range[ref].bytes.begin);
        });
        now_.each(name, [&](std::uint32_t ref, const std::string& look) {
            if (const auto were = out.looks.find(look); were != out.looks.end()) {
                out.as.emplace(ref, &were->second);
            }
        });
    }
    return out;
}

std::uint32_t Compared::ordinal_before(std::uint32_t def) const {
    const auto [known, fresh] = ordinals_.try_emplace(def);
    if (fresh) {
        const FileFacts& indexed = record_->extracted->facts();
        const auto was = def_like(buffer_, def, indexed);
        known->second =
            was == analysis::extract::kNone ? buffer_.defs.ordinal[def] : indexed.defs.ordinal[was];
    }
    return known->second;
}

std::shared_ptr<const Compared>
DocView::compared(const std::shared_ptr<const indexer::FileRecord>& record,
                  const std::stop_token& stop) const {
    const FileFacts& buffer = facts(stop);
    const std::scoped_lock lock(compared_mutex_);
    if (compared_ == nullptr || compared_->record() != record) {
        compared_ = std::make_shared<const Compared>(record, buffer);
    }
    return compared_;
}

} // namespace ulsp::lsp::detail
