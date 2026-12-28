// Included by the patched copy of tree-sitter's query.c, just above ts_query_cursor__advance
// (tree-sitter-query.cmake; upstream's C style, MIT as it is).
//
// Most nodes of a tree concern no pattern of a query: none starts at them, and no match in
// progress waits for one at their depth. Upstream finds out about each node's siblings,
// field, supertypes, parent and range before it looks; here it looks first.

// The first of the states that the current node can say anything to. They are in the order of the
// depth they began at, and none waits for a node more levels below it than its pattern has: in
// `a.b().c().d()` each call waits for its arguments, but those further out for nodes further up.
// From where one went on (`changed_depth`), all are to be compared with each other again.
static uint32_t ts_query_cursor__first_concerned(const TSQueryCursor *self) {
  if (self->states_out_of_order) return 0;
  uint32_t deepest = self->query->deepest_step;
  uint32_t start_depth = self->depth > deepest ? self->depth - deepest : 0;
  if (self->changed_depth < start_depth) start_depth = self->changed_depth;
  uint32_t i = self->states.size;
  while (i > 0 && array_get(&self->states, i - 1)->start_depth >= start_depth) i--;
  return i;
}

// Whether a match in progress has to be told of the current node: it waits for one at this
// depth, or one went since they were last compared with each other, which upstream does again at
// every node (another may be finished now).
static bool ts_query_cursor__awaits_node(const TSQueryCursor *self) {
  if (self->changed_depth != UINT32_MAX) return true;
  for (unsigned i = ts_query_cursor__first_concerned(self); i < self->states.size; i++) {
    const QueryState *state = array_get(&self->states, i);
    const QueryStep *step = array_get(&self->query->steps, state->step_index);
    if ((uint32_t)state->start_depth + (uint32_t)step->depth == self->depth) return true;
  }
  return false;
}

static bool ts_query_cursor__parent_is_error(const TSQueryCursor *self) {
  TSNode parent_node = ts_tree_cursor_parent_node(&self->cursor);
  return !ts_node_is_null(parent_node) && ts_node_symbol(parent_node) == ts_builtin_sym_error;
}

// Whether the current node, and whether its parent, has a part in the cursor's range.
static void ts_query_cursor__intersect_range(
  const TSQueryCursor *self,
  TSNode node,
  bool *node_intersects_range,
  bool *parent_intersects_range
) {
  uint32_t start_byte = ts_node_start_byte(node);

  // Without a range, all is in it but what ends where the text begins.
  if (
    start_byte > 0 &&
    self->start_byte == 0 && self->end_byte == UINT32_MAX &&
    point_eq(self->start_point, POINT_ZERO) && point_eq(self->end_point, POINT_MAX)
  ) {
    *node_intersects_range = true;
    *parent_intersects_range = true;
    return;
  }

  TSNode parent_node = ts_tree_cursor_parent_node(&self->cursor);
  uint32_t end_byte = ts_node_end_byte(node);
  TSPoint start_point = ts_node_start_point(node);
  TSPoint end_point = ts_node_end_point(node);
  bool is_empty = start_byte == end_byte;

  bool parent_precedes_range = !ts_node_is_null(parent_node) && (
    ts_node_end_byte(parent_node) <= self->start_byte ||
    point_lte(ts_node_end_point(parent_node), self->start_point)
  );
  bool parent_follows_range = !ts_node_is_null(parent_node) && (
    ts_node_start_byte(parent_node) >= self->end_byte ||
    point_gte(ts_node_start_point(parent_node), self->end_point)
  );
  bool node_precedes_range =
    parent_precedes_range ||
    end_byte < self->start_byte ||
    point_lt(end_point, self->start_point) ||
    (!is_empty && end_byte == self->start_byte) ||
    (!is_empty && point_eq(end_point, self->start_point));
  bool node_follows_range = parent_follows_range || (
    start_byte >= self->end_byte ||
    point_gte(start_point, self->end_point)
  );
  *parent_intersects_range = !parent_precedes_range && !parent_follows_range;
  *node_intersects_range = !node_precedes_range && !node_follows_range;
}

// Whether `node` has none of the fields of a list in the query's `negated_fields`.
static bool ts_query_cursor__lacks_fields(
  const TSQueryCursor *self,
  TSNode node,
  uint16_t negated_field_list_id
) {
  const TSFieldId *field_id = array_get(&self->query->negated_fields, negated_field_list_id);
  for (; *field_id; field_id++) {
    if (ts_node_child_by_field_id(node, *field_id).id) return false;
  }
  return true;
}
