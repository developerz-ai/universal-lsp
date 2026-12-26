// Who uses a class through an association. `has_many :lines` stands in the body of Rails' `Order`
// and gives it a method `lines` that no definition in the code has, so the edge to `Line` is from
// the class itself. To go on from there to all that names Order ties a change of `Line` to code
// that has nothing to do with lines, and through it to each other model: they hold one another.
//
// What a proven walk goes on from is what calls `lines` in the class, on itself. That another
// `order.lines` is one of them nobody can say without the type of `order`; it is a guess.
#ifndef ULSP_ENGINE_SRC_INDEX_ASSOCIATION_USERS_HPP
#define ULSP_ENGINE_SRC_INDEX_ASSOCIATION_USERS_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

class AssociationUsers {
public:
    /// `snap` must outlive it.
    explicit AssociationUsers(const IndexSnapshot& snap) : snap_(snap) {}

    /// Of `uses`, the certain uses of `node`, takes out those by an association, and puts in one
    /// from each method that calls it. What was taken out: the classes that have one.
    std::vector<QueryEdge> follow(std::uint32_t node, std::vector<QueryEdge>& uses);

private:
    using Row = analysis::index::Row;

    /// The methods of class `holder` that call an association with `held` on themselves; nullopt:
    /// the class has none with it, and uses it itself.
    std::optional<std::vector<std::uint32_t>> callers(Row holder, Row held);

    const analysis::extract::FileFacts& facts(std::uint32_t file);

    const IndexSnapshot& snap_;
    std::map<std::uint32_t, std::shared_ptr<const analysis::extract::FileFacts>> read_; // by file
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ASSOCIATION_USERS_HPP
