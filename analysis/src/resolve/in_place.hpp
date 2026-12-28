// The members of a type that is written in place, `scene` of `{ scene: Scene }`: definitions of
// the file, held by the one around the type (`create.scene`), which its hint says the place of.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_IN_PLACE_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_IN_PLACE_HPP

#include "file_record.hpp"
#include "outcome.hpp"

namespace ulsp::analysis::resolve {

/// What `name` is in the type `in` of the file `record` (extract::kInPlace), used as `context`.
Outcome member_in_place(const FileRecord& record, const TypeIn& in, Sid name,
                        extract::RefContext context);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_IN_PLACE_HPP
