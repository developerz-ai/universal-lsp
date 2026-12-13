// Included by the patched copy of tree-sitter's query.c, just above
// ts_query__perform_analysis (tree-sitter-query.cmake; upstream's C style, MIT as it is).
//
// What can follow a child is a fact of the parse table, not of the pattern being
// analyzed. Upstream derives it again for every analysis state, by walking the whole
// table row and searching the subgraph for each symbol in it; here that happens once
// per query for each (parse state, parent symbol, child index).

/*
 * AnalysisSuccessor - One way to step past a child of a hypothetical node. Entries
 * keep the order in which the parse table and the subgraph give them.
 */
typedef struct {
  TSStateId state;
  TSSymbol symbol;         // the child's grammar symbol
  TSSymbol visible_symbol; // its alias or public symbol, zero if it is hidden
  TSFieldId field_id;      // the production's own field; the parent's goes first
  uint8_t child_index;
  bool done;
} AnalysisSuccessor;

typedef struct {
  uint64_t key;            // zero for a free slot
  uint32_t start;          // into `entries`
  uint32_t end;
} AnalysisSuccessorSlot;

typedef struct {
  AnalysisSuccessorSlot *slots;
  uint32_t slot_count;     // zero or a power of two
  uint32_t used_count;
  Array(AnalysisSuccessor) entries;
} AnalysisSuccessorCache;

static void analysis_successor_cache__delete(AnalysisSuccessorCache *self) {
  ts_free(self->slots);
  array_delete(&self->entries);
}

static AnalysisSuccessorSlot *analysis_successor_cache__find(
  const AnalysisSuccessorCache *self,
  uint64_t key
) {
  uint32_t index = (uint32_t)((key * UINT64_C(0x9E3779B97F4A7C15)) >> 32);
  for (;; index++) {
    AnalysisSuccessorSlot *slot = &self->slots[index & (self->slot_count - 1)];
    if (slot->key == 0 || slot->key == key) return slot;
  }
}

static void analysis_successor_cache__grow(AnalysisSuccessorCache *self) {
  AnalysisSuccessorSlot *old_slots = self->slots;
  uint32_t old_count = self->slot_count;
  self->slot_count = old_count ? old_count * 2 : 1024;
  self->slots = ts_calloc(self->slot_count, sizeof(AnalysisSuccessorSlot));
  for (uint32_t i = 0; i < old_count; i++) {
    if (old_slots[i].key) *analysis_successor_cache__find(self, old_slots[i].key) = old_slots[i];
  }
  ts_free(old_slots);
}

// Follow every possible path in the parse table, but only visit states that
// are part of the given subgraph.
static void analysis_successor_cache__fill(
  AnalysisSuccessorCache *self,
  const TSLanguage *language,
  const AnalysisSubgraph *subgraph,
  TSStateId parse_state,
  unsigned child_index
) {
  LookaheadIterator lookahead_iterator = ts_language_lookaheads(language, parse_state);
  while (ts_lookahead_iterator__next(&lookahead_iterator)) {
    TSSymbol sym = lookahead_iterator.symbol;

    AnalysisSubgraphNode successor = {
      .state = parse_state,
      .child_index = child_index,
    };
    if (lookahead_iterator.action_count) {
      const TSParseAction *action = &lookahead_iterator.actions[lookahead_iterator.action_count - 1];
      if (action->type == TSParseActionTypeShift) {
        if (!action->shift.extra) {
          successor.state = action->shift.state;
          successor.child_index++;
        }
      } else {
        continue;
      }
    } else if (lookahead_iterator.next_state != 0) {
      successor.state = lookahead_iterator.next_state;
      successor.child_index++;
    } else {
      continue;
    }

    unsigned node_index, exists;
    array_search_sorted_with(
      &subgraph->nodes,
      analysis_subgraph_node__compare, &successor,
      &node_index, &exists
    );
    for (; node_index < subgraph->nodes.size; node_index++) {
      AnalysisSubgraphNode *node = array_get(&subgraph->nodes, node_index);
      if (node->state != successor.state || node->child_index != successor.child_index) break;

      // Use the subgraph to determine what alias and field will eventually be applied
      // to this child node.
      TSSymbol alias = ts_language_alias_at(language, node->production_id, child_index);
      TSSymbol visible_symbol = alias
        ? alias
        : language->symbol_metadata[sym].visible
          ? language->public_symbol_map[sym]
          : 0;
      TSFieldId field_id = 0;
      const TSFieldMapEntry *field_map, *field_map_end;
      ts_language_field_map(language, node->production_id, &field_map, &field_map_end);
      for (; field_map != field_map_end; field_map++) {
        if (!field_map->inherited && field_map->child_index == child_index) {
          field_id = field_map->field_id;
          break;
        }
      }
      array_push(&self->entries, ((AnalysisSuccessor) {
        .state = successor.state,
        .symbol = sym,
        .visible_symbol = visible_symbol,
        .field_id = field_id,
        .child_index = successor.child_index,
        .done = node->done,
      }));
    }
  }
}

// The successors are `entries[start]` up to `entries[end]` of the returned slot.
static AnalysisSuccessorSlot analysis_successor_cache__get(
  AnalysisSuccessorCache *self,
  const TSLanguage *language,
  const AnalysisSubgraph *subgraph,
  TSStateId parse_state,
  unsigned child_index
) {
  if (self->used_count * 2 >= self->slot_count) analysis_successor_cache__grow(self);

  // The low bit keeps every key apart from a free slot.
  uint64_t key =
    (uint64_t)parse_state << 33 |
    (uint64_t)subgraph->symbol << 17 |
    (uint64_t)child_index << 1 |
    1;
  AnalysisSuccessorSlot *slot = analysis_successor_cache__find(self, key);
  if (slot->key == 0) {
    slot->key = key;
    slot->start = self->entries.size;
    analysis_successor_cache__fill(self, language, subgraph, parse_state, child_index);
    slot->end = self->entries.size;
    self->used_count++;
  }
  return *slot;
}
