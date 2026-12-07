// The verb handlers: each turns a Session into an Answer. Index lifecycle
// verbs live in verbs_index.cpp, questions in verbs_query.cpp, doctor in
// verbs_doctor.cpp.
#ifndef ULSP_ENGINE_CLI_VERBS_HPP
#define ULSP_ENGINE_CLI_VERBS_HPP

#include "cli/session.hpp"

namespace ulsp::cli {

Answer verb_init(Session& s);
Answer verb_sync(Session& s);
Answer verb_index(Session& s);
Answer verb_settle(Session& s);
Answer verb_status(Session& s);
Answer verb_doctor(Session& s);

Answer verb_search(Session& s);
Answer verb_symbol(Session& s);
Answer verb_relations(Session& s);
Answer verb_impact(Session& s);
Answer verb_path(Session& s);
Answer verb_affected(Session& s);
Answer verb_cycles(Session& s);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_CLI_VERBS_HPP
