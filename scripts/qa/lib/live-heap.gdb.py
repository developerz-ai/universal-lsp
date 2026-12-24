# Run by scripts/qa/lib/live-heap.ts inside gdb, attached to a running `ulsp`: prints the
# bytes of the blocks in use in every thread's mimalloc heap, and of the pages that hold
# them. Reads memory and calls nothing: the process goes on as it was.
import gdb

used = area = heaps = 0
for thread in gdb.selected_inferior().threads():
    thread.switch()
    heap = gdb.parse_and_eval("_mi_heap_default")
    if int(heap) == 0:
        continue
    heaps += 1
    queues = heap["pages"]
    low, high = queues.type.range()
    for queue in range(low, high + 1):
        page = queues[queue]["first"]
        while int(page) != 0:
            used += int(page["used"]) * int(page["block_size"])
            area += int(page["slice_count"]) * 65536
            page = page["next"]
print(f"live-heap used={used} area={area} heaps={heaps}")
