#include "graph-lite.h"

#include <cstring>

extern "C" {

void graph_lite_version(int* major, int* minor, int* patch) {
    if (major)
        *major = GRAPH_LITE_BINARY_VERSION_MAJOR;
    if (minor)
        *minor = GRAPH_LITE_BINARY_VERSION_MINOR;
    if (patch)
        *patch = GRAPH_LITE_BINARY_VERSION_PATCH;
}

graph_lite_status graph_lite_check_version(int major, int minor, int patch) {
    if (major == GRAPH_LITE_BINARY_VERSION_MAJOR && minor == GRAPH_LITE_BINARY_VERSION_MINOR &&
        patch == GRAPH_LITE_BINARY_VERSION_PATCH) {
        return GRAPH_LITE_OK;
    }
    return GRAPH_LITE_ERR_VERSION_MISMATCH;
}

const char* graph_lite_version_string(void) {
    return GRAPH_LITE_BINARY_VERSION_STRING;
}

const char* graph_lite_status_string(graph_lite_status status) {
    /* A range-checked table, not a switch: the enum is int-wide by construction,
     * so a caller compiled against a DIFFERENT version of this header can pass a
     * code this build has never heard of. That must produce an ordinary string,
     * not an unhandled case nobody tested.
     *
     * Index == code. Adding a status means appending here and to the enum, in
     * that order, and never renumbering — the numbers are the ABI. */
    static const char* const kMessages[] = {
        "ok",
        "invalid argument",
        "out of memory",
        "not found",
        "i/o error",
        "corrupt data",
        // Also what a load of a file in another format version returns; the
        // format is not migrated, so the fix is a fresh save.
        "version mismatch (for a file: re-create it from its source and save it with this library)",
        "buffer too small",
        "end of iteration",
        "no path",
        "unsupported on this platform",
        "read only",
    };
    // Read the bits, never load the enum: a negative code is outside the enum's
    // C++ value range (0..INT_MAX), so even loading it is UB (clang -fsanitize=enum).
    static_assert(sizeof(int) == sizeof(graph_lite_status));
    int code = 0;
    std::memcpy(&code, &status, sizeof code);
    const int count = static_cast<int>(sizeof(kMessages) / sizeof(kMessages[0]));

    if (code < 0 || code >= count) {
        /* Never NULL: a binding that has to null-check an error-message getter
         * will eventually forget, and then a bad code becomes a crash in someone
         * else's runtime instead of a readable string. */
        return "unknown status";
    }
    return kMessages[code];
}

} // extern "C"
