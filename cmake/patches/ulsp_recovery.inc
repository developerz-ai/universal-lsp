// How often tree-sitter began error recovery at each place of a text (tree-sitter-recovery.cmake;
// upstream's C style, MIT as it is).
#ifndef ULSP_RECOVERY_H_
#define ULSP_RECOVERY_H_

#include "./array.h"

typedef struct {
  uint32_t position;
  uint32_t count;
} UlspRecovery;

typedef Array(UlspRecovery) UlspRecoveryArray;

// No text that ended had more than 37 errors at one place, those of all the versions of the parse that
// failed there together: 700,000 changed pieces of real files in sixteen languages, and whole ones cut
// off, or with a bracket or a quote too many.
static const uint32_t ULSP_MAX_RECOVERIES = 100;

// Counts one more that begins at `position`. Is it one too many?
static bool ulsp_recovery_is_stuck(UlspRecoveryArray *self, uint32_t position) {
  uint32_t index, exists;
  array_search_sorted_by(self, .position, position, &index, &exists);
  if (exists) {
    return ++array_get(self, index)->count > ULSP_MAX_RECOVERIES;
  }
  UlspRecovery first = {position, 1};
  if (index == self->size) {
    array_push(self, first); // most often, and array_insert makes room for one alone
  } else {
    array_insert(self, index, first);
  }
  return false;
}

#endif
