# The third change to tree-sitter's query.c: how a run walks over a tree. Included by
# tree-sitter-query.cmake, which says what it is for.

# The depth a match began at takes the 32 bits of its list of captures, whose
# number is one of 16.
_ulsp_replace_query([=[
  uint32_t capture_list_id;
  uint16_t start_depth;
]=] [=[
  uint32_t start_depth;
  uint16_t capture_list_id;
]=])
_ulsp_replace_query([=[
  Array(PatternEntry) pattern_map;
]=] [=[
  Array(PatternEntry) pattern_map;
  // By symbol, one more than the place in `pattern_map` of the first pattern that starts at it.
  Array(uint32_t) first_patterns;
  uint16_t deepest_step; // the most levels between where a pattern starts and one of its steps
]=])
_ulsp_replace_query([=[
  bool on_visible_node;
  bool ascending;
]=] [=[
  // The least depth a state began at that went since the states were compared with each other:
  // another of its pattern may be finished now. UINT32_MAX: none did.
  uint32_t changed_depth;
  bool on_visible_node;
  bool ascending;
]=])
_ulsp_replace_query([=[
static inline void ts_query__pattern_map_insert(
]=] [=[
// Fills `first_patterns`. An error's symbol is past the language's: it is searched for.
static void ts_query__index_first_patterns(TSQuery *self) {
  array_clear(&self->first_patterns);
  array_grow_by(&self->first_patterns, ts_language_symbol_count(self->language));
  for (uint32_t i = self->pattern_map.size; i > self->wildcard_root_pattern_count; i--) {
    TSSymbol symbol = array_get(&self->steps,
      array_get(&self->pattern_map, i - 1)->step_index
    )->symbol;
    if (symbol < self->first_patterns.size) {
      *array_get(&self->first_patterns, symbol) = i;
    }
  }
}

static void ts_query__find_deepest_step(TSQuery *self) {
  for (uint32_t i = 0; i < self->steps.size; i++) {
    uint16_t depth = array_get(&self->steps, i)->depth;
    if (depth != PATTERN_DONE_MARKER && depth > self->deepest_step) self->deepest_step = depth;
  }
}

static inline bool ts_query__first_pattern(
  const TSQuery *self,
  TSSymbol symbol,
  uint32_t *result
) {
  if (symbol >= self->first_patterns.size) {
    return ts_query__pattern_map_search(self, symbol, result);
  }
  uint32_t place = *array_get(&self->first_patterns, symbol);
  *result = place - 1u;
  return place > 0;
}

static inline void ts_query__pattern_map_insert(
]=])
_ulsp_replace_query([=[
    .pattern_map = array_new(),
]=] [=[
    .pattern_map = array_new(),
    .first_patterns = array_new(),
]=])
_ulsp_replace_query([=[
  array_delete(&self->string_buffer);
  return self;
}
]=] [=[
  array_delete(&self->string_buffer);
  ts_query__index_first_patterns(self);
  ts_query__find_deepest_step(self);
  return self;
}
]=])
_ulsp_replace_query([=[
  if (self) {
    array_delete(&self->steps);
    array_delete(&self->pattern_map);
]=] [=[
  if (self) {
    array_delete(&self->steps);
    array_delete(&self->pattern_map);
    array_delete(&self->first_patterns);
]=])
# A pattern of any node (`(_)`) that is turned off is counted no longer: upstream goes on, and reads
# as many entries of what may be an empty array.
_ulsp_replace_query([=[
    if (pattern->pattern_index == pattern_index) {
      array_erase(&self->pattern_map, i);
      i--;
    }
  }
]=] [=[
    if (pattern->pattern_index == pattern_index) {
      array_erase(&self->pattern_map, i);
      if (i < self->wildcard_root_pattern_count) self->wildcard_root_pattern_count--;
      i--;
    }
  }
  ts_query__index_first_patterns(self);
]=])
_ulsp_replace_query([=[
  self->on_visible_node = true;
  self->next_state_id = 0;
]=] [=[
  self->on_visible_node = true;
  self->changed_depth = UINT32_MAX;
  self->next_state_id = 0;
]=])
_ulsp_replace_query([=[
// Walk the tree, processing patterns until at least one pattern finishes,
]=] [=[
#include "query_walk.inc"

// Walk the tree, processing patterns until at least one pattern finishes,
]=])
# Where the walk is, for a callback that is asked once in a hundred steps.
_ulsp_replace_query([=[
    if (self->query_options && self->query_options->progress_callback) {
      self->query_state.current_byte_offset]=] [=[
    if (
      self->operation_count == 0 &&
      self->query_options && self->query_options->progress_callback
    ) {
      self->query_state.current_byte_offset]=])
# On the way up as down, only the states that the node can concern.
_ulsp_replace_query([=[
        for (unsigned i = 0, n = self->states.size; i < n; i++) {
          QueryState *state = array_get(&self->states, i);
          QueryStep *step = array_get(&self->query->steps, state->step_index);

          // If a state completed]=] [=[
        for (unsigned i = ts_query_cursor__first_concerned(self), n = self->states.size; i < n; i++) {
          QueryState *state = array_get(&self->states, i);
          QueryStep *step = array_get(&self->query->steps, state->step_index);

          // If a state completed]=])
_ulsp_replace_query([=[
            array_push(&self->finished_states, *state);
            did_match = true;
            deleted_count++;
]=] [=[
            array_push(&self->finished_states, *state);
            did_match = true;
            ts_query_cursor__state_goes(self, state);
            deleted_count++;
]=])
_ulsp_replace_query([=[
              state->capture_list_id
            );
            deleted_count++;
]=] [=[
              state->capture_list_id
            );
            ts_query_cursor__state_goes(self, state);
            deleted_count++;
]=])
_ulsp_replace_query([=[
      TSNode parent_node = ts_tree_cursor_parent_node(&self->cursor);

      uint32_t start_byte = ts_node_start_byte(node);
]=] [=[
      bool node_intersects_range, parent_intersects_range;
      ts_query_cursor__intersect_range(
        self, node, &node_intersects_range, &parent_intersects_range
      );

      TSSymbol symbol = 0;
      uint32_t first_pattern = 0;
      bool starts_pattern = false;
      if (self->on_visible_node) {
        symbol = ts_node_symbol(node);
        starts_pattern = ts_query__first_pattern(self->query, symbol, &first_pattern);
      }
      const bool may_start = starts_pattern || self->query->wildcard_root_pattern_count > 0;

      if (self->on_visible_node && (may_start || ts_query_cursor__awaits_node(self))) {
]=] "        bool is_named = ts_node_is_named(node);")
_ulsp_replace_query([=[
        bool parent_is_error =
          !ts_node_is_null(parent_node) &&
          ts_node_symbol(parent_node) == ts_builtin_sym_error;
]=] [=[
        bool parent_is_error = may_start && ts_query_cursor__parent_is_error(self);
]=])
_ulsp_replace_query([=[
        unsigned i;
        if (ts_query__pattern_map_search(self->query, symbol, &i)) {
]=] [=[
        unsigned i = first_pattern;
        if (starts_pattern) {
]=])
# Which fields a node must not have (`!receiver`), a list for each pattern that says so, mostly the
# same one: looked for once a node, and only where the rest of the step matches.
_ulsp_replace_query([=[
        // Update all of the in-progress states with current node.
        for (unsigned j = 0, copy_count = 0; j < self->states.size; j += 1 + copy_count) {
]=] [=[
        uint16_t absent_list_id = 0;
        bool fields_absent = true;

        // Update the in-progress states that this node can concern.
        const uint32_t first_told = ts_query_cursor__first_concerned(self);
        for (unsigned j = first_told, copy_count = 0; j < self->states.size; j += 1 + copy_count) {
]=])
_ulsp_replace_query([=[
          if (step->negated_field_list_id) {
]=] [=[
          if (node_does_match && step->negated_field_list_id) {
            if (step->negated_field_list_id != absent_list_id) {
              absent_list_id = step->negated_field_list_id;
              fields_absent = ts_query_cursor__lacks_fields(self, node, absent_list_id);
            }
            node_does_match = fields_absent;
          }

]=] "          // Remove states immediately if it is ever clear that they cannot match.")
_ulsp_replace_query([=[
        for (unsigned j = 0; j < self->states.size; j++) {
          QueryState *state = array_get(&self->states, j);
          if (state->dead) {
            array_erase(&self->states, j);
]=] [=[
        // Further up only where a state went, or was given up for another's captures just now.
        const uint32_t first_compared = ts_query_cursor__first_concerned(self);
        for (unsigned j = first_compared; j < first_told; j++) {
          array_get(&self->states, j)->has_in_progress_alternatives = false;
        }
        self->changed_depth = UINT32_MAX;
        for (unsigned j = first_compared; j < self->states.size; j++) {
          QueryState *state = array_get(&self->states, j);
          if (state->dead) {
            ts_query_cursor__state_goes(self, state);
            array_erase(&self->states, j);
]=])
_ulsp_replace_query([=[
                capture_list_pool_release(&self->capture_list_pool, other_state->capture_list_id);
]=] [=[
                capture_list_pool_release(&self->capture_list_pool, other_state->capture_list_id);
                ts_query_cursor__state_goes(self, other_state);
]=])
_ulsp_replace_query([=[
                capture_list_pool_release(&self->capture_list_pool, state->capture_list_id);
                array_erase(&self->states, j);
]=] [=[
                capture_list_pool_release(&self->capture_list_pool, state->capture_list_id);
                ts_query_cursor__state_goes(self, state);
                array_erase(&self->states, j);
]=])
_ulsp_replace_query([=[
                array_erase(&self->states, (uint32_t)(state - self->states.contents));
]=] [=[
                ts_query_cursor__state_goes(self, state);
                array_erase(&self->states, (uint32_t)(state - self->states.contents));
]=])
_ulsp_replace_query([=[
        other_state->capture_list_id = NONE;
        other_state->dead = true;
]=] [=[
        other_state->capture_list_id = NONE;
        other_state->dead = true;
        ts_query_cursor__state_goes(self, other_state);
]=])
# What else takes a state out: a match its caller removes, and one given up for a capture.
_ulsp_replace_query([=[
      array_erase(&self->states, i);
      return;
]=] [=[
      ts_query_cursor__state_goes(self, state);
      array_erase(&self->states, i);
      return;
]=])
_ulsp_replace_query([=[
      array_erase(&self->states, first_unfinished_state_index);
]=] [=[
      ts_query_cursor__state_goes(self, array_get(&self->states, first_unfinished_state_index));
      array_erase(&self->states, first_unfinished_state_index);
]=])
_ulsp_replace_query([=[
static void ts_query_cursor__add_state(
]=] [=[
static void ts_query_cursor__state_goes(TSQueryCursor *self, const QueryState *state) {
  if (state->start_depth < self->changed_depth) self->changed_depth = state->start_depth;
}

// The states of a node are looked for from the last one back (`first_concerned`): behind one out
// of this order a match would be lost, and nothing would say so.
static void ts_query_cursor__check_order(const TSQueryCursor *self, uint32_t index) {
  uint32_t start_depth = array_get(&self->states, index)->start_depth;
  ts_assert(index == 0 || array_get(&self->states, index - 1)->start_depth <= start_depth);
  ts_assert(
    index + 1 == self->states.size ||
    start_depth <= array_get(&self->states, index + 1)->start_depth
  );
}

static void ts_query_cursor__add_state(
]=])
_ulsp_replace_query([=[
    .needs_parent = step->depth == 1,
    .dead = false,
  }));
]=] [=[
    .needs_parent = step->depth == 1,
    .dead = false,
  }));
  ts_query_cursor__check_order(self, index);
]=])
_ulsp_replace_query([=[
  array_insert(&self->states, state_index + 1, copy);
]=] [=[
  array_insert(&self->states, state_index + 1, copy);
  ts_query_cursor__check_order(self, state_index + 1);
]=])
# A list of captures is looked for behind those that are known to be in use, and not from the first.
_ulsp_replace_query([=[
  uint32_t free_capture_list_count;
} CaptureListPool;
]=] [=[
  uint32_t free_capture_list_count;
  // No list before this one is free.
  uint16_t first_free;
} CaptureListPool;
]=])
_ulsp_replace_query([=[
  self->free_capture_list_count = self->list.size;
]=] [=[
  self->free_capture_list_count = self->list.size;
  self->first_free = 0;
]=])
_ulsp_replace_query([=[
    for (uint16_t i = 0; i < (uint16_t)self->list.size; i++) {
      if (array_get(&self->list, i)->size == UINT32_MAX) {
        array_clear(array_get(&self->list, i));
        self->free_capture_list_count--;
]=] [=[
    for (uint16_t i = self->first_free; i < (uint16_t)self->list.size; i++) {
      if (array_get(&self->list, i)->size == UINT32_MAX) {
        array_clear(array_get(&self->list, i));
        self->free_capture_list_count--;
        self->first_free = i + 1;
]=])
_ulsp_replace_query([=[
  array_get(&self->list, id)->size = UINT32_MAX;
  self->free_capture_list_count++;
]=] [=[
  array_get(&self->list, id)->size = UINT32_MAX;
  self->free_capture_list_count++;
  if (id < self->first_free) self->first_free = id;
]=])
