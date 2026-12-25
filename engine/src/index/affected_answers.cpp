#include "index/affected_answers.hpp"

#include <cstddef>
#include <iterator>
#include <utility>
#include <vector>

namespace ulsp::indexer {

void add_start_doubts(std::size_t, bool outside_declared, std::vector<Doubt> starts_doubt,
                      AffectedTests& out) {
    if (outside_declared) {
        out.doubts.insert(out.doubts.end(), std::make_move_iterator(starts_doubt.begin()),
                          std::make_move_iterator(starts_doubt.end()));
    } else {
        out.doubts = std::move(starts_doubt);
        out.all = out.all || !out.doubts.empty();
    }
}

void finish_doubts(bool outside_declared, std::vector<Doubt> found, AffectedTests& out) {
    out.doubts = std::move(found);
    if (!outside_declared) {
        out.all = out.all || !out.doubts.empty();
        return;
    }
    for (const Doubt& doubt : out.doubts) {
        if (doubt.kind != DoubtKind::entry_point) {
            out.all = true;
        }
    }
}

} // namespace ulsp::indexer
