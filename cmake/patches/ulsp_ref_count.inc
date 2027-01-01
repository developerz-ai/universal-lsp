// How many own a subtree of tree-sitter (tree-sitter-ref-count.cmake). What another owner did before
// he let go is seen by who reads that he has.
#ifndef ULSP_REF_COUNT_H_
#define ULSP_REF_COUNT_H_

#include "./subtree.h"

#include <stddef.h>
#include <string.h>

static inline uint32_t ulsp_ref_count(const SubtreeHeapData *data) {
#ifdef __ATOMIC_ACQUIRE
  return __atomic_load_n(&data->ref_count, __ATOMIC_ACQUIRE);
#else
  return data->ref_count; // volatile, which MSVC reads so
#endif
}

// What ts_subtree_clone copies: the children and, behind them, the subtree, `size` in all. But for
// the count, which others change meanwhile: the copy has one of its own.
static inline void ulsp_copy_subtree(void *to, const void *from, size_t size) {
  const size_t count = size - sizeof(SubtreeHeapData) + offsetof(SubtreeHeapData, ref_count);
  const size_t behind = count + sizeof(uint32_t);
  memcpy(to, from, count);
  memcpy((char *)to + behind, (const char *)from + behind, size - behind);
}

#endif
