// The workspace-wide name tables: simple name -> definitions and qualified
// name -> definitions, across every live file. Per-module export tables live
// on the FileRecord; these are the "globally unique name" and "qualified
// path" steps of lookup.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_QUALIFIED_NAMES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_QUALIFIED_NAMES_HPP

#include "file_record.hpp"

#include <cstddef>
#include <iterator>
#include <span>
#include <vector>

namespace ulsp::analysis::resolve {

struct NameEntry {
    SymRef ref;
    Sid family = 0;
    extract::DefKind kind = extract::DefKind::function;
    /// Not nested in a function or method: visible beyond its own body.
    bool global = false;
    /// Internal linkage (Visibility::file): no other file's lookup lands on it.
    bool file_local = false;
};

/// An ordered borrowed posting list. Views and iterators are valid until
/// the next mutation of their QualifiedNames table.
class NameEntries {
public:
    class Iterator {
    public:
        using iterator_concept = std::forward_iterator_tag;
        using value_type = NameEntry;
        using difference_type = std::ptrdiff_t;

        Iterator() = default;

        const NameEntry& operator*() const { return rows_[*at_]; }

        const NameEntry* operator->() const { return &**this; }

        Iterator& operator++() {
            ++at_;
            return *this;
        }

        Iterator operator++(int) {
            const auto old = *this;
            ++*this;
            return old;
        }

        bool operator==(const Iterator&) const = default;

    private:
        friend class NameEntries;
        using Position = std::span<const std::uint32_t>::iterator;

        Iterator(const NameEntry* rows, Position at) : rows_(rows), at_(at) {}

        const NameEntry* rows_ = nullptr;
        Position at_{};
    };

    Iterator begin() const { return {rows_, slots_.begin()}; }

    Iterator end() const { return {rows_, slots_.end()}; }

    bool empty() const noexcept { return slots_.empty(); }

    std::size_t size() const noexcept { return slots_.size(); }

private:
    friend class QualifiedNames;

    NameEntries(const NameEntry* rows, std::span<const std::uint32_t> slots)
        : rows_(rows), slots_(slots) {}

    const NameEntry* rows_;
    std::span<const std::uint32_t> slots_;
};

class QualifiedNames {
public:
    void reserve(std::size_t definitions);
    void add(FileId file, const FileRecord& record);
    void remove(FileId file, const FileRecord& record);

    NameEntries by_name(Sid name) const;
    NameEntries by_qname(Sid qname) const;
    std::span<const FileId> in_package(Sid package) const;

private:
    using Slot = std::uint32_t;
    static constexpr Slot multiple = Slot{1} << 31;
    static constexpr Slot absent = extract::kNone;

    class Postings {
    public:
        std::span<const Slot> find(Sid key) const;
        void add(Sid key, Slot row);
        void remove(Sid key, FileId file, QualifiedNames& owner, bool reclaim);

    private:
        struct Group {
            std::vector<Slot> rows;
            Slot next_free = absent;
        };

        FlatMap<Sid, Slot> keys_;
        std::vector<Group> groups_;
        Slot free_group_ = absent;
    };

    Slot acquire(NameEntry entry);
    void release(Slot row) noexcept;
    void remove_package(FileId file, const FileRecord& record);

    std::vector<NameEntry> rows_;
    Slot free_row_ = absent;
    Postings names_;
    Postings qnames_;
    FlatMap<Sid, std::vector<FileId>> packages_;
};

/// Whether `def` is nested in a function or method body.
bool nested_in_body(const extract::FileFacts& facts, std::uint32_t def);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_QUALIFIED_NAMES_HPP
