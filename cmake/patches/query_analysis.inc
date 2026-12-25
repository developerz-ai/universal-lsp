// Included by the patched copy of tree-sitter's query.c, just above ts_query_new
// (tree-sitter-query.cmake; upstream's C style, MIT as it is). The functions of
// analysis/parse/query_analysis.h: all that ts_query__analyze_patterns writes, to bytes and
// back.
//
// The bytes: the counts of steps, patterns and repeat symbols, a byte of flags a step, a
// byte a pattern, two bytes a symbol. Numbers are two bytes, the low one first.
#include "query_analysis.h"

typedef struct {
  char *contents;
  uint32_t capacity;
  uint32_t size;           // may pass the capacity: what is past it is counted, not written
} AnalysisWriter;

static void analysis_writer__byte(AnalysisWriter *self, unsigned value) {
  if (self->size < self->capacity) self->contents[self->size] = (char)value;
  self->size++;
}

static void analysis_writer__number(AnalysisWriter *self, unsigned value) {
  analysis_writer__byte(self, value & 0xff);
  analysis_writer__byte(self, value >> 8 & 0xff);
}

static unsigned analysis__number(const char *bytes, uint32_t at) {
  return (uint8_t)bytes[at] | (unsigned)(uint8_t)bytes[at + 1] << 8;
}

uint32_t ts_query_analysis(const TSQuery *self, char *buffer, uint32_t size) {
  AnalysisWriter writer = {.contents = buffer, .capacity = size};
  analysis_writer__number(&writer, self->steps.size);
  analysis_writer__number(&writer, self->patterns.size);
  analysis_writer__number(&writer, self->repeat_symbols_with_rootless_patterns.size);
  for (uint32_t i = 0; i < self->steps.size; i++) {
    const QueryStep *step = array_get(&self->steps, i);
    analysis_writer__byte(&writer,
      (unsigned)step->contains_captures |
      (unsigned)step->root_pattern_guaranteed << 1 |
      (unsigned)step->parent_pattern_guaranteed << 2
    );
  }
  for (uint32_t i = 0; i < self->patterns.size; i++) {
    analysis_writer__byte(&writer, array_get(&self->patterns, i)->is_non_local);
  }
  for (uint32_t i = 0; i < self->repeat_symbols_with_rootless_patterns.size; i++) {
    analysis_writer__number(
      &writer,
      *array_get(&self->repeat_symbols_with_rootless_patterns, i)
    );
  }
  return writer.size;
}

// In place of ts_query__analyze_patterns. False if the bytes are not of this query.
static bool ts_query__recall_analysis(TSQuery *self, const char *bytes, uint32_t size) {
  if (size < 6) return false;
  const uint32_t step_count = analysis__number(bytes, 0);
  const uint32_t pattern_count = analysis__number(bytes, 2);
  const uint32_t symbol_count = analysis__number(bytes, 4);
  if (
    step_count != self->steps.size ||
    pattern_count != self->patterns.size ||
    size != 6 + step_count + pattern_count + 2 * symbol_count
  ) return false;

  uint32_t at = 6;
  for (uint32_t i = 0; i < step_count; i++, at++) {
    QueryStep *step = array_get(&self->steps, i);
    step->contains_captures = bytes[at] & 1;
    step->root_pattern_guaranteed = bytes[at] >> 1 & 1;
    step->parent_pattern_guaranteed = bytes[at] >> 2 & 1;
  }
  for (uint32_t i = 0; i < pattern_count; i++, at++) {
    array_get(&self->patterns, i)->is_non_local = bytes[at] & 1;
  }
  for (uint32_t i = 0; i < symbol_count; i++, at += 2) {
    array_push(&self->repeat_symbols_with_rootless_patterns, analysis__number(bytes, at));
  }
  return true;
}
