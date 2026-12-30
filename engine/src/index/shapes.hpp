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

private:
    using Row = analysis::index::Row;

    struct Type {
        std::map<std::string_view, Row> members; // of its bases too
        /// A base is not here, and may have more.
        bool open_ended = false;
        /// It has a private member, so that no other class is one.
        bool closed = false;
        /// A `Protocol`.
        bool protocol = false;
    };

    const Type& type(std::uint32_t node);
    /// Those called `name`, one of the snapshot's, in every type: looked for once, as thousands of
    /// classes have a `dispose` and each may be asked for.
    const std::vector<Row>& used_members(std::string_view name);
    /// Whether an object may be of the type that has `member` without having that. False too once
    /// the time is up, and `cut_` then.
    bool optional(Row member);
    bool has_shape_of(std::uint32_t own, std::uint32_t asked);

    const IndexSnapshot& snap_;
    const NameScan& scan_;
    ScanTime& time_;
    bool cut_ = false;
    /// The file read last: the members of one type are asked for together.
    std::optional<std::uint32_t> held_file_;
    std::optional<FileText> held_;
    std::map<std::uint32_t, Type> types_;
    std::map<Row, bool> optional_;
    std::map<std::string_view, std::vector<Row>> used_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SHAPES_HPP
