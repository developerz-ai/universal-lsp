// How many own a subtree of tree-sitter (tree-sitter-ref-count.cmake). What another owner did before
// he let go is seen by who reads that he has.
#ifndef ULSP_REF_COUNT_H_
#define ULSP_REF_COUNT_H_

#include "./subtree.h"

static inline uint32_t ulsp_ref_count(const SubtreeHeapData *data) {
#ifdef __ATOMIC_ACQUIRE
  return __atomic_load_n(&data->ref_count, __ATOMIC_ACQUIRE);
#else
  return data->ref_count; // volatile, which MSVC reads so
#endif
}

#endif
