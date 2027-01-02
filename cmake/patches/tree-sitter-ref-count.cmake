# Writes `ulsp_subtree.c`, `ulsp_parser.c` and the amalgamation that includes them (`lib.c`) into
# ${TREE_SITTER_PATCHED}: upstream's files from ${TREE_SITTER_SRC}, but for how they read the count of
# a subtree's owners, and for parser.c's error recovery (tree-sitter-recovery.cmake).
#
# Copies of one tree are given to several threads (ts_tree_copy), which count their subtrees up and
# down with atomic operations. Upstream reads the count as any other number: in an assertion before
# each of them, where "one owner" says that a subtree may be changed in place, as each edit of an
# open file asks, and with the rest of a subtree that is copied because it has more. The thread that
# is the last to let go wrote its count after it had read the subtree; who then takes it for his own
# has to see that it did. ThreadSanitizer names each pair.
#
# The copies have names of their own, which lib.c says. Under upstream's name a copy only stood in
# front of the original: neither ninja nor ccache asks for a file that was not there when it compiled
# lib.c, so both kept the object that they had, without the patch.
file(READ "${TREE_SITTER_SRC}/lib.c" _lib)
foreach(_file IN ITEMS subtree.c parser.c)
    if(_file STREQUAL "subtree.c")
        set(_sha256 "ec4c8ca9e9957ab1effcf1ba36d6820b751c2ded0276e2d332c787eabb1265c8")
        set(_reads 8)
    else()
        set(_sha256 "2323c6ddf34f2b4430dde7492834f13683579278ce509a835c6d6bd90be87515")
        set(_reads 2)
    endif()
    file(SHA256 "${TREE_SITTER_SRC}/${_file}" _actual)
    if(NOT _actual STREQUAL _sha256)
        message(FATAL_ERROR
            "tree-sitter's ${_file} changed (sha256 ${_actual}, the local patch was written for ${_sha256}). "
            "Fix: read where it reads `ref_count` without an atomic operation, and update the sha256 and "
            "the number of these places in cmake/patches/tree-sitter-ref-count.cmake; or drop the patch if "
            "upstream reads it atomically.")
    endif()
    file(READ "${TREE_SITTER_SRC}/${_file}" _source)
    set(_read "([a-z_]+)\\.ptr->ref_count (==|>|!=) ")
    string(REGEX MATCHALL "${_read}" _found "${_source}")
    list(LENGTH _found _count)
    if(NOT _count EQUAL _reads)
        message(FATAL_ERROR "tree-sitter's ${_file} reads `ref_count` at ${_count} places, not ${_reads}")
    endif()
    string(REGEX REPLACE "${_read}" "ulsp_ref_count(\\1.ptr) \\2 " _source "${_source}")
    if(_file STREQUAL "subtree.c")
        set(_copy "  memcpy(new_children, old_children, alloc_size);\n")
        string(FIND "${_source}" "${_copy}" _at)
        if(_at EQUAL -1)
            message(FATAL_ERROR "tree-sitter's ts_subtree_clone copies a subtree another way")
        endif()
        string(REPLACE "${_copy}" "  ulsp_copy_subtree(new_children, old_children, alloc_size);\n"
            _source "${_source}")
    else()
        include("${CMAKE_CURRENT_LIST_DIR}/tree-sitter-recovery.cmake")
    endif()
    # Behind the last header of its own, which both files have.
    set(_header "#include \"./ts_assert.h\"\n")
    string(FIND "${_source}" "${_header}" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "tree-sitter's ${_file} no longer includes ts_assert.h")
    endif()
    string(REPLACE "${_header}" "${_header}#include \"./ulsp_ref_count.inc\"\n" _source "${_source}")
    file(CONFIGURE OUTPUT "${TREE_SITTER_PATCHED}/ulsp_${_file}" CONTENT "${_source}" @ONLY)
    string(FIND "${_lib}" "#include \"./${_file}\"\n" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "tree-sitter's lib.c no longer includes ${_file}")
    endif()
    string(REPLACE "#include \"./${_file}\"\n" "#include \"./ulsp_${_file}\"\n" _lib "${_lib}")
endforeach()
file(CONFIGURE OUTPUT "${TREE_SITTER_PATCHED}/lib.c" CONTENT "${_lib}" @ONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/ulsp_ref_count.inc" "${TREE_SITTER_PATCHED}/ulsp_ref_count.inc" COPYONLY)
