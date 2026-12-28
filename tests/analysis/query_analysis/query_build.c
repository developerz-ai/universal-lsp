// Compiled twice, once per query.c: QUERY_BUILD is the prefix of its names
// (query_names.h) and the include path says which file it is.
#include "query_build.h"

#include <query.c>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef Array(char) Text;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void
print(Text* out, const char* format, ...) {
    char line[512];
    va_list args;
    va_start(args, format);
    const int length = vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (length < 0 || (size_t)length >= sizeof(line)) {
        abort();
    }
    // Not array_extend: it reallocates to the size it needs, so for every line, and a sanitizer's
    // realloc copies all that was written before it.
    const uint32_t at = out->size;
    array_grow_by(out, (uint32_t)length);
    memcpy(out->contents + at, line, (size_t)length);
}

static void describe_step(Text* out, uint32_t index, const QueryStep* step) {
    print(out, "step %u: symbol %u/%u field %u captures", index, step->symbol,
          step->supertype_symbol, step->field);
    for (unsigned i = 0; i < MAX_STEP_CAPTURE_COUNT; i++) {
        print(out, " %u", step->capture_ids[i]);
    }
    print(out,
          " depth %u alternative %u negated %u named %d immediate %d last %d pass %d dead %d "
          "alternative_immediate %d missing %d contains_captures %d root_guaranteed %d "
          "parent_guaranteed %d\n",
          step->depth, step->alternative_index, step->negated_field_list_id, step->is_named,
          step->is_immediate, step->is_last_child, step->is_pass_through, step->is_dead_end,
          step->alternative_is_immediate, step->is_missing, step->contains_captures,
          step->root_pattern_guaranteed, step->parent_pattern_guaranteed);
}

static void describe(Text* out, TSQuery* query, uint32_t length) {
    for (uint32_t i = 0; i < query->steps.size; i++) {
        describe_step(out, i, array_get(&query->steps, i));
    }
    for (uint32_t i = 0; i < query->pattern_map.size; i++) {
        const PatternEntry* entry = array_get(&query->pattern_map, i);
        print(out, "entry: step %u pattern %u rooted %d\n", entry->step_index, entry->pattern_index,
              entry->is_rooted);
    }
    for (uint32_t i = 0; i < ts_query_pattern_count(query); i++) {
        print(out, "pattern %u: rooted %d non_local %d\n", i, ts_query_is_pattern_rooted(query, i),
              ts_query_is_pattern_non_local(query, i));
    }
    for (uint32_t i = 0; i < query->repeat_symbols_with_rootless_patterns.size; i++) {
        print(out, "rootless repeat: %u\n",
              *array_get(&query->repeat_symbols_with_rootless_patterns, i));
    }
    print(out, "guaranteed at: ");
    for (uint32_t i = 0; i < length; i++) {
        print(out, "%d", ts_query_is_pattern_guaranteed_at_step(query, i));
    }
    print(out, "\n");
}

static void write_captures(Text* out, const TSQueryMatch* match) {
    print(out, "pattern %u:", match->pattern_index);
    for (uint16_t i = 0; i < match->capture_count; i++) {
        const TSQueryCapture* capture = &match->captures[i];
        print(out, " %u=%s[%u,%u)", capture->index, ts_node_type(capture->node),
              ts_node_start_byte(capture->node), ts_node_end_byte(capture->node));
    }
    print(out, "\n");
}

static void run_limited(Text* out, const TSQuery* query, TSNode root, uint32_t begin, uint32_t end,
                        uint32_t start_depth, uint32_t match_limit) {
    TSQueryCursor* cursor = ts_query_cursor_new();
    ts_query_cursor_set_match_limit(cursor, match_limit);
    ts_query_cursor_set_max_start_depth(cursor, start_depth);
    if (!ts_query_cursor_set_byte_range(cursor, begin, end)) {
        abort();
    }
    print(out, "bytes [%u,%u) from depth %u\n", begin, end, start_depth);
    TSQueryMatch match = {0};
    ts_query_cursor_exec(cursor, query, root);
    while (ts_query_cursor_next_match(cursor, &match)) {
        write_captures(out, &match);
    }
    print(out, "exceeded %d\n", ts_query_cursor_did_exceed_match_limit(cursor));
    uint32_t which = 0;
    ts_query_cursor_exec(cursor, query, root);
    while (ts_query_cursor_next_capture(cursor, &match, &which)) {
        print(out, "%u of ", which);
        write_captures(out, &match);
    }
    ts_query_cursor_delete(cursor);
}

static void run(Text* out, const TSQuery* query, TSNode root, uint32_t begin, uint32_t end,
                uint32_t start_depth) {
    run_limited(out, query, root, begin, end, start_depth, 2048);
}

/// `query`, or why there is none; and deletes it.
static char* examined(TSQuery* query, TSQueryError error, uint32_t error_offset, uint32_t length,
                      const TSNode* roots, size_t root_count) {
    Text out = array_new();
    if (query == NULL) {
        print(&out, "error %d at %u", (int)error, error_offset);
    } else {
        describe(&out, query, length);
        for (size_t i = 0; i < root_count; i++) {
            const uint32_t size = ts_node_end_byte(roots[i]);
            run(&out, query, roots[i], 0, UINT32_MAX, UINT32_MAX);
            run(&out, query, roots[i], 0, size / 2, UINT32_MAX);
            run(&out, query, roots[i], size / 3, size / 3 + 1, UINT32_MAX);
            run(&out, query, roots[i], size / 2, size - size / 4, UINT32_MAX);
            run(&out, query, roots[i], 0, UINT32_MAX, 0);
            run(&out, query, roots[i], 0, UINT32_MAX, 2);
            // Matches are given up for others from the first nodes on.
            run_limited(&out, query, roots[i], 0, UINT32_MAX, UINT32_MAX, 3);
        }
        // Every other pattern off, as a language's locals query runs for an index. Not where one
        // starts at any node: the release still counts it then, and reads past its patterns.
        const bool named = query->wildcard_root_pattern_count == 0;
        for (uint32_t i = 0; i < ts_query_pattern_count(query); i += 2) {
            ts_query_disable_pattern(query, i);
        }
        for (size_t i = 0; named && i < root_count; i++) {
            run(&out, query, roots[i], 0, UINT32_MAX, UINT32_MAX);
        }
        ts_query_delete(query);
    }
    array_push(&out, '\0');
    return out.contents;
}

char* QUERY_JOIN(QUERY_BUILD, examine)(const TSLanguage* language, const char* source,
                                       uint32_t length, const TSNode* roots, size_t root_count) {
    uint32_t error_offset = 0;
    TSQueryError error = TSQueryErrorNone;
    TSQuery* query = ts_query_new(language, source, length, &error_offset, &error);
    return examined(query, error, error_offset, length, roots, root_count);
}

#ifdef ULSP_ANALYSIS_PARSE_QUERY_ANALYSIS_H // only the patched file includes it
char* QUERY_JOIN(QUERY_BUILD, examine_recalled)(const TSLanguage* language, const char* source,
                                                uint32_t length, const TSNode* roots,
                                                size_t root_count) {
    uint32_t error_offset = 0;
    TSQueryError error = TSQueryErrorNone;
    TSQuery* query = ts_query_new(language, source, length, &error_offset, &error);
    if (query != NULL) {
        const uint32_t size = ts_query_analysis(query, NULL, 0);
        char* analysis = malloc(size);
        if (analysis == NULL || ts_query_analysis(query, analysis, size) != size) {
            abort();
        }
        ts_query_delete(query);
        query =
            ts_query_new_analyzed(language, source, length, analysis, size, &error_offset, &error);
        free(analysis);
    }
    return examined(query, error, error_offset, length, roots, root_count);
}
#endif
