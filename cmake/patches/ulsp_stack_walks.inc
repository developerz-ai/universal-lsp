// Two walks over the graph that tree-sitter's stack is, as loops (tree-sitter-recovery.cmake;
// upstream's C style, MIT as it is). Included by the patched copy of stack.c, in the place of the
// second.

static void stack_node_release(
  StackNode *self,
  StackNodeArray *pool,
  SubtreePool *subtree_pool
) {
  ts_assert(self->ref_count != 0);
  self->ref_count--;
  if (self->ref_count > 0) return;

  // Those that nobody owns any more, and that still own what is before them.
  self->next_unowned = NULL;
  StackNode *unowned = self;
  while (unowned) {
    StackNode *node = unowned;
    unowned = node->next_unowned;
    for (unsigned i = 0; i < node->link_count; i++) {
      StackLink link = node->links[i];
      if (link.subtree.ptr) ts_subtree_release(subtree_pool, link.subtree);
      ts_assert(link.node->ref_count != 0);
      link.node->ref_count--;
      if (link.node->ref_count == 0) {
        link.node->next_unowned = unowned;
        unowned = link.node;
      }
    }

    if (pool->size < MAX_NODE_POOL_SIZE) {
      array_push(pool, node);
    } else {
      ts_free(node);
    }
  }
}

// Adds `link` to `self`, but for one case: where a link of `self` leads to a node that `link.node`
// can be merged into, returns that node, which is to have the links of `link.node`.
static StackNode *stack_node__add_link(
  StackNode *self,
  StackLink link,
  SubtreePool *subtree_pool
) {
  if (link.node == self) return NULL;

  for (int i = 0; i < self->link_count; i++) {
    StackLink *existing_link = &self->links[i];
    if (stack__subtree_is_equivalent(existing_link->subtree, link.subtree)) {
      // In general, we preserve ambiguities until they are removed from the stack
      // during a pop operation where multiple paths lead to the same node. But in
      // the special case where two links directly connect the same pair of nodes,
      // we can safely remove the ambiguity ahead of time without changing behavior.
      if (existing_link->node == link.node) {
        if (
          ts_subtree_dynamic_precedence(link.subtree) >
          ts_subtree_dynamic_precedence(existing_link->subtree)
        ) {
          ts_subtree_retain(link.subtree);
          ts_subtree_release(subtree_pool, existing_link->subtree);
          existing_link->subtree = link.subtree;
          self->dynamic_precedence =
            link.node->dynamic_precedence + ts_subtree_dynamic_precedence(link.subtree);
        }
        return NULL;
      }

      // If the previous nodes are mergeable, merge them too.
      if (
        existing_link->node->state == link.node->state &&
        existing_link->node->position.bytes == link.node->position.bytes &&
        existing_link->node->error_cost == link.node->error_cost
      ) {
        return existing_link->node;
      }
    }
  }

  if (self->link_count == MAX_LINK_COUNT) return NULL;

  stack_node_retain(link.node);
  unsigned node_count = link.node->node_count;
  int dynamic_precedence = link.node->dynamic_precedence;
  self->links[self->link_count++] = link;

  if (link.subtree.ptr) {
    ts_subtree_retain(link.subtree);
    node_count += stack__subtree_node_count(link.subtree);
    dynamic_precedence += ts_subtree_dynamic_precedence(link.subtree);
  }

  if (node_count > self->node_count) self->node_count = node_count;
  if (dynamic_precedence > self->dynamic_precedence) self->dynamic_precedence = dynamic_precedence;
  return NULL;
}

// `self` is to have `link`, and `into` the links of `link.node`, of which it has `count` already.
typedef struct {
  StackNode *self;
  StackLink link;
  StackNode *into;
  int count;
} StackMerge;

static void stack_node_add_link(
  StackNode *self,
  StackLink link,
  SubtreePool *subtree_pool
) {
  Array(StackMerge) merges = array_new();
  for (;;) {
    StackNode *into = stack_node__add_link(self, link, subtree_pool);
    if (into) {
      StackMerge merge = {self, link, into, 0};
      array_push(&merges, merge);
    }

    // What is merged has given its links away: those before it go on.
    while (merges.size > 0) {
      StackMerge *merge = array_back(&merges);
      if (merge->count < merge->link.node->link_count) break;
      int32_t dynamic_precedence = merge->link.node->dynamic_precedence;
      if (merge->link.subtree.ptr) {
        dynamic_precedence += ts_subtree_dynamic_precedence(merge->link.subtree);
      }
      if (dynamic_precedence > merge->self->dynamic_precedence) {
        merge->self->dynamic_precedence = dynamic_precedence;
      }
      merges.size--;
    }
    if (merges.size == 0) break;

    StackMerge *merge = array_back(&merges);
    self = merge->into;
    link = merge->link.node->links[merge->count++];
  }
  array_delete(&merges);
}
