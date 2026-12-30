// The symbols of one name that a scan asks about. Of a thousand methods called `perform` each
// asks what every place means that writes the word, and most places are proven to be or to mean
// one of them: to nearly all of the others such a place is somebody else's. This finds those it
// may be more to, by what the rules of index/name_verdict.hpp go by, so that nobody asks for the
// rest: a thousand questions, not a million.
#ifndef ULSP_ENGINE_SRC_INDEX_ASKED_NAME_HPP
#define ULSP_ENGINE_SRC_INDEX_ASKED_NAME_HPP

#include "engine/index/index_snapshot.hpp"
#include "index/name_subject.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// A place that is, or by certain edges means, the definitions `rows` and nothing else.
struct ProvenPlace {
    std::vector<analysis::index::Row> rows;
    bool definition = false;
};

class AskedName {
public:
    /// `snap` and `text`, the name, must outlive it.
    AskedName(const IndexSnapshot& snap, std::string_view text);

    void add(std::size_t symbol, const NameSubject& subject);

    std::string_view text() const noexcept { return text_; }

    /// More definitions than an uncertain reference has candidates (NameSubject::crowded).
    bool crowded() const noexcept { return crowded_; }

    /// Those asked about, ascending. The scan takes out what it is done with.
    std::vector<std::size_t>& symbols() noexcept { return symbols_; }

    std::span<const std::size_t> symbols() const noexcept { return symbols_; }

    /// Those that `place` may be something to but somebody else's, ascending, whether they are
    /// still in symbols() or not. Null: any.
    /// Several files may ask at once.
    std::optional<std::vector<std::size_t>> concerned(const ProvenPlace& place) const;

private:
    using Symbols = std::vector<std::size_t>;

    /// What a type inherits from, however far, as FileNames::related goes: by name. Null: more
    /// than that looks at, so it may be anything.
    std::optional<std::set<std::string_view>> bases(std::string_view type) const;
    /// Those whose own type inherits from one called `type`, or it from theirs
    /// (FileNames::related). Null: too many types to tell.
    const std::optional<Symbols>& relatives(const std::string& type) const;

    const IndexSnapshot& snap_;
    std::string_view text_;
    bool crowded_ = false;
    /// One is a case of a template, or named as a page names things: other rules hold.
    bool special_ = false;
    bool types_ = false; // one is a type
    Symbols symbols_;
    Symbols by_attribute_; // those that this is NameSubject::attribute of: other rules hold
    /// indexer::of_any_type and adds_to_another: each definition may be theirs.
    Symbols of_any_type_;
    analysis::FlatMap<std::uint32_t, Symbols> by_node_;
    analysis::FlatMap<std::uint32_t, Symbols> by_qualified_; // SymbolTable::qname_sid
    analysis::StringMap<Symbols> by_type_;                   // members, by the type's name
    /// Of each type asked about, worked out once for all the files. Two types are looked at from
    /// below: a base that thousands inherit from has as many below it, and each of those a few
    /// above.
    mutable std::mutex relatives_mutex_;
    mutable bool bases_read_ = false;
    mutable std::map<std::string_view, Symbols> by_base_; // members, by what their type is made of
    mutable Symbols of_too_many_;                         // whose type has too many bases to tell
    mutable std::map<std::string, std::optional<Symbols>> relatives_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ASKED_NAME_HPP
