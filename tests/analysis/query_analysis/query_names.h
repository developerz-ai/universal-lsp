// Gives every function query.c exports a name of its own, so two builds of the file
// link into one test beside the runtime's. A name missing here is a duplicate symbol
// at link time, never a silent mix-up.
#ifndef ULSP_TESTS_ANALYSIS_QUERY_NAMES_H
#define ULSP_TESTS_ANALYSIS_QUERY_NAMES_H

#define QUERY_JOIN_(prefix, name) prefix##name
#define QUERY_JOIN(prefix, name) QUERY_JOIN_(prefix, name)
#define QUERY_NAME(name) QUERY_JOIN(QUERY_BUILD, name)

#define ts_query_analysis QUERY_NAME(query_analysis)
#define ts_query_capture_count QUERY_NAME(query_capture_count)
#define ts_query_capture_name_for_id QUERY_NAME(query_capture_name_for_id)
#define ts_query_capture_quantifier_for_id QUERY_NAME(query_capture_quantifier_for_id)
#define ts_query_cursor__compare_captures QUERY_NAME(query_cursor__compare_captures)
#define ts_query_cursor__compare_nodes QUERY_NAME(query_cursor__compare_nodes)
#define ts_query_cursor_delete QUERY_NAME(query_cursor_delete)
#define ts_query_cursor_did_exceed_match_limit QUERY_NAME(query_cursor_did_exceed_match_limit)
#define ts_query_cursor_exec QUERY_NAME(query_cursor_exec)
#define ts_query_cursor_exec_with_options QUERY_NAME(query_cursor_exec_with_options)
#define ts_query_cursor_match_limit QUERY_NAME(query_cursor_match_limit)
#define ts_query_cursor_new QUERY_NAME(query_cursor_new)
#define ts_query_cursor_next_capture QUERY_NAME(query_cursor_next_capture)
#define ts_query_cursor_next_match QUERY_NAME(query_cursor_next_match)
#define ts_query_cursor_remove_match QUERY_NAME(query_cursor_remove_match)
#define ts_query_cursor_set_byte_range QUERY_NAME(query_cursor_set_byte_range)
#define ts_query_cursor_set_match_limit QUERY_NAME(query_cursor_set_match_limit)
#define ts_query_cursor_set_max_start_depth QUERY_NAME(query_cursor_set_max_start_depth)
#define ts_query_cursor_set_point_range QUERY_NAME(query_cursor_set_point_range)
#define ts_query_cursor_set_timeout_micros QUERY_NAME(query_cursor_set_timeout_micros)
#define ts_query_cursor_timeout_micros QUERY_NAME(query_cursor_timeout_micros)
#define ts_query_delete QUERY_NAME(query_delete)
#define ts_query_disable_capture QUERY_NAME(query_disable_capture)
#define ts_query_disable_pattern QUERY_NAME(query_disable_pattern)
#define ts_query_end_byte_for_pattern QUERY_NAME(query_end_byte_for_pattern)
#define ts_query_is_pattern_guaranteed_at_step QUERY_NAME(query_is_pattern_guaranteed_at_step)
#define ts_query_is_pattern_non_local QUERY_NAME(query_is_pattern_non_local)
#define ts_query_is_pattern_rooted QUERY_NAME(query_is_pattern_rooted)
#define ts_query_new QUERY_NAME(query_new)
#define ts_query_new_analyzed QUERY_NAME(query_new_analyzed)
#define ts_query_pattern_count QUERY_NAME(query_pattern_count)
#define ts_query_predicates_for_pattern QUERY_NAME(query_predicates_for_pattern)
#define ts_query_start_byte_for_pattern QUERY_NAME(query_start_byte_for_pattern)
#define ts_query__step_is_fallible QUERY_NAME(query__step_is_fallible)
#define ts_query_string_count QUERY_NAME(query_string_count)
#define ts_query_string_value_for_id QUERY_NAME(query_string_value_for_id)

#endif // ULSP_TESTS_ANALYSIS_QUERY_NAMES_H
