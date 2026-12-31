// What a class may stand for though it says of nothing that it is built on it: TypeScript takes
// whatever has the members, and so does a `Protocol` of Python. Who calls a method of the type that
// is asked for may run the one of the class, and no edge says so (NameUses::by_shape).
#ifndef ULSP_ENGINE_SRC_INDEX_SHAPES_HPP
#define ULSP_ENGINE_SRC_INDEX_SHAPES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "index/file_judge.hpp"
#include "index/file_text.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

class Shapes {
public:
    /// Borrows all of them.
    Shapes(const IndexSnapshot& snap, const NameScan& scan, ScanTime& time)
        : snap_(snap), scan_(scan), time_(time) {}

    /// The members of the name of `node`, one of a class, that something uses, in the types whose
    /// members that class has: dense nodes, by row. Nothing where the time was up before it was
    /// known, for whether a member may be missing stands in a file.
    std::optional<std::vector<std::uint32_t>> stood_for(std::uint32_t node);

    /// Those of them that a rename of the one leaves another program with: of an interface, a type
    /// or a Protocol, and all of whose members the class is seen to have. A field of one where none
    /// has to be there is left out, for any class with a `name` fits that; so is what is of a
    /// class, for which few code gives another, and what an unseen base may have.
    std::optional<std::vector<std::uint32_t>> fits(std::uint32_t node);

private:
    using Row = analysis::index::Row;

    struct Type {
        std::map<std::string_view, Row> members; // of its bases too
        /// A base is not here, and may have more.
        bool open_ended = false;
        /// It has a private member, so that no other class is one.
        bool closed = false;
    };

    /// The used members of one name, by what a class has to have beside it. Thousands of classes
    /// have a `dispose`, and so have the types that each may stand for: of those it is compared
    /// with the ones whose rarest member it has.
    struct Asked {
        std::map<std::string_view, std::vector<Row>> by_rarest;
        std::vector<Row> of_any; // nothing has to be there: each member may be missing
    };

    const Type& type(std::uint32_t node);
    /// Those called `name`, one of the snapshot's, in every type that goes by its shape.
    std::vector<Row> used_members(std::string_view name, bool script);
    /// used_members(), put in order once. Null where the time was up.
    const Asked* asked(std::string_view name, bool script);
    /// Whether an object may be of the type that has `member` without having that. False too once
    /// the time is up, and `cut_` then.
    bool optional(Row member);
    bool has_all(const Type& own, const Type& asked);

    const IndexSnapshot& snap_;
    const NameScan& scan_;
    ScanTime& time_;
    bool cut_ = false;
    /// The file read last: the members of one type are asked for together.
    std::optional<std::uint32_t> held_file_;
    std::optional<FileText> held_;
    std::map<std::uint32_t, Type> types_;
    std::map<Row, bool> optional_;
    std::map<std::pair<std::string_view, bool>, Asked> asked_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SHAPES_HPP
