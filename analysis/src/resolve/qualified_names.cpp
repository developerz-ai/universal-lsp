#include "qualified_names.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

core::InvariantError too_many_postings() {
    return {"resolve::QualifiedNames", "posting count exceeds its 31-bit slot space",
            "index fewer definitions in this workspace"};
}

} // namespace

std::span<const QualifiedNames::Slot> QualifiedNames::Postings::find(Sid key) const {
    const auto it = keys_.find(key);
    if (it == keys_.end()) {
        return {};
    }
    const auto slot = it->second;
    return (slot & multiple) != 0 ? std::span<const Slot>(groups_[slot ^ multiple].rows)
                                  : std::span<const Slot>(&it->second, 1);
}

void QualifiedNames::Postings::add(Sid key, Slot row) {
    const auto [it, inserted] = keys_.try_emplace(key, row);
    if (inserted) {
        return;
    }
    if ((it->second & multiple) != 0) {
        groups_[it->second ^ multiple].rows.push_back(row);
        return;
    }

    std::vector<Slot> rows{it->second, row};
    Slot group = free_group_;
    if (group == absent) {
        if (groups_.size() >= multiple) {
            throw too_many_postings();
        }
        group = static_cast<Slot>(groups_.size());
        groups_.push_back({std::move(rows)});
    } else {
        auto& reused = groups_[group];
        free_group_ = reused.next_free;
        reused.rows = std::move(rows);
    }
    it->second = group | multiple;
}

void QualifiedNames::Postings::remove(Sid key, FileId file, QualifiedNames& owner, bool reclaim) {
    const auto it = keys_.find(key);
    if (it == keys_.end()) {
        return;
    }
    const auto matches = [&](Slot row) {
        if (owner.rows_[row].ref.file != file) {
            return false;
        }
        if (reclaim) {
            owner.release(row);
        }
        return true;
    };
    const auto slot = it->second;
    if ((slot & multiple) == 0) {
        if (matches(slot)) {
            keys_.erase(it);
        }
        return;
    }

    const auto group = slot ^ multiple;
    auto& current = groups_[group];
    std::erase_if(current.rows, matches);
    if (current.rows.size() > 1) {
        return;
    }
    if (current.rows.empty()) {
        keys_.erase(it);
    } else {
        it->second = current.rows.front();
    }
    std::vector<Slot>{}.swap(current.rows);
    current.next_free = free_group_;
    free_group_ = group;
}

void QualifiedNames::reserve(std::size_t definitions) {
    if (definitions > multiple) {
        throw too_many_postings();
    }
    rows_.reserve(definitions);
}

QualifiedNames::Slot QualifiedNames::acquire(NameEntry entry) {
    if (free_row_ != absent) {
        const auto row = free_row_;
        free_row_ = rows_[row].ref.def;
        rows_[row] = entry;
        return row;
    }
    if (rows_.size() >= multiple) {
        throw too_many_postings();
    }
    const auto row = static_cast<Slot>(rows_.size());
    rows_.push_back(entry);
    return row;
}

void QualifiedNames::release(Slot row) noexcept {
    // Only the qualified table recycles rows, while removing their last posting.
    rows_[row].ref.def = free_row_;
    free_row_ = row;
}

bool nested_in_body(const extract::FileFacts& facts, std::uint32_t def) {
    for (auto p = facts.defs.parent[def]; p != extract::kNone; p = facts.defs.parent[p]) {
        const auto k = facts.defs.kind[p];
        if (k == extract::DefKind::function || k == extract::DefKind::method) {
            return true;
        }
    }
    return false;
}

void QualifiedNames::add(FileId file, const FileRecord& record) {
    const auto& facts = record.surface();
    if (!facts.package.empty()) {
        const auto [it, inserted] = packages_.try_emplace(record.package);
        try {
            it->second.push_back(file);
        } catch (...) {
            if (inserted) {
                packages_.erase(it);
            }
            throw;
        }
    }

    std::optional<Slot> pending;
    try {
        for (std::uint32_t d = 0; d < record.def_name.size(); ++d) {
            pending = acquire({.ref = {file, d},
                               .family = record.family,
                               .kind = facts.defs.kind[d],
                               .global = !nested_in_body(facts, d),
                               .file_local = !record.header && facts.defs.visibility[d] ==
                                                                   extract::Visibility::file});
            names_.add(record.def_name[d], *pending);
            qnames_.add(record.def_qname[d], *pending);
            pending.reset();
        }
    } catch (...) {
        remove(file, record);
        if (pending) {
            release(*pending);
        }
        throw;
    }
}

void QualifiedNames::remove_package(FileId file, const FileRecord& record) {
    if (!record.surface().package.empty()) {
        const auto it = packages_.find(record.package);
        std::erase(it->second, file);
        if (it->second.empty()) {
            packages_.erase(it);
        }
    }
}

void QualifiedNames::remove(FileId file, const FileRecord& record) {
    remove_package(file, record);
    // Remove all simple-name references before recycling any shared rows.
    record.by_name.for_each_name([&](Sid name) { names_.remove(name, file, *this, false); });
    for (const Sid name : record.def_qname) {
        qnames_.remove(name, file, *this, true);
    }
}

NameEntries QualifiedNames::by_name(Sid name) const {
    return {rows_.data(), names_.find(name)};
}

NameEntries QualifiedNames::by_qname(Sid qname) const {
    return {rows_.data(), qnames_.find(qname)};
}

std::span<const FileId> QualifiedNames::in_package(Sid package) const {
    const auto it = packages_.find(package);
    return it == packages_.end() ? std::span<const FileId>{} : std::span<const FileId>(it->second);
}

} // namespace ulsp::analysis::resolve
