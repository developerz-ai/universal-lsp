# Run by scripts/qa/lib/live-heap.ts inside gdb, attached to a running `ulsp`: prints the
# bytes of the blocks in use in mimalloc's heap, and of the pages that hold them. Goes by the
# segments and not by the heaps of the threads: what a thread that has ended left behind is in
# no heap, and gdb finds no thread-local variable in a static binary. Reads memory and calls
# nothing: the process goes on as it was.
import gdb

WORD = gdb.lookup_type("mi_segment_t").pointer().sizeof
SLICE = 1 << (13 + 3)  # MI_SEGMENT_SLICE_SIZE, on 64 bits
SEGMENT = SLICE << 9  # MI_SEGMENT_SIZE
memory = gdb.selected_inferior()


def word(address):
    return int.from_bytes(memory.read_memory(address, WORD).tobytes(), "little")


def bits(address, count):
    for field in range((count + 8 * WORD - 1) // (8 * WORD)):
        value = word(address + field * WORD)
        while value:
            low = value & -value
            yield field * 8 * WORD + low.bit_length() - 1
            value ^= low


def segments():
    """Where one begins: those of the arenas, and those the system gave one by one."""
    arenas = gdb.parse_and_eval("'arena.c'::mi_arenas")
    for i in range(int(gdb.parse_and_eval("'arena.c'::mi_arena_count"))):
        arena = arenas[i].dereference()
        start, count = int(arena["start"]), int(arena["block_count"])
        taken = set(bits(int(arena["blocks_inuse"].address), count))
        at = 0
        while at < count:
            if at not in taken:
                at += 1
                continue
            segment = start + at * SEGMENT
            yield segment
            at += max(1, -(-int(view(segment)["segment_size"]) // SEGMENT))
    parts = gdb.parse_and_eval("mi_segment_map")
    low, high = parts.type.range()
    for i in range(low, high + 1):
        if int(parts[i]) != 0:
            entries = parts[i].dereference()["map"]
            count = entries.type.sizeof * 8
            for bit in bits(int(entries.address), count):
                yield (i * count + bit) * SEGMENT


segment_type = gdb.lookup_type("mi_segment_t").pointer()


def view(segment):
    return gdb.Value(segment).cast(segment_type).dereference()


def freed_beside(page):
    """Blocks another thread freed: they count as in use until the owner of the page takes them."""
    count, block = 0, int(page["xthread_free"]) & ~3
    while block != 0 and count < int(page["used"]):
        count, block = count + 1, word(block)
    return count


used = area = waiting = left = found = 0
for at in segments():
    segment = view(at)
    found += 1
    orphan = int(segment["thread_id"]) == 0
    i, entries = int(segment["segment_info_slices"]), int(segment["slice_entries"])
    while i < entries:
        page = segment["slices"][i]
        size, count = int(page["block_size"]), max(1, int(page["slice_count"]))
        if size > 1 and int(page["used"]) != 0:  # 0 or 1: a span without a page
            freed = freed_beside(page) * size
            used += int(page["used"]) * size - freed
            waiting += freed
            area += count * SLICE
            left += count * SLICE if orphan else 0
        i += count
print(f"live-heap used={used} area={area} waiting={waiting} left={left} segments={found}")
