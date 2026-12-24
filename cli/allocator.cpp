#include "allocator.hpp"

#include <mimalloc.h>

namespace ulsp::cli {

void set_up_allocator() {
    // Pages a parse has freed are what the next parse asks for, a few milliseconds later. By
    // default mimalloc gives them back to the kernel after 10, which stops every thread of the
    // process that runs to drop its mappings, and the pages are faulted in again at once: on a
    // virtual machine with busy neighbours a quarter to 40% of the processor time of a cold
    // index (docs/engine/performance.md). Ten times as long keeps most of them, for 3 to 5%
    // more memory at the peak. What must go back at once is collected by name
    // (engine/core/heap.hpp), whatever this says.
    mi_option_set_default(mi_option_purge_delay, 100);
}

} // namespace ulsp::cli
