# The checks every fetched input passes, as side-effect-free functions so they run
# under `cmake -P` too (scripts/deps.test.ts drives them there).

# ulsp_download_pinned(<url> <sha256> <dest>)
#
# Publishes <url> at <dest>, once per cache however many configures race for it.
# The directory lock spans the existence check, the download, its sha256 check and
# the rename: two build trees on a cold shared cache would otherwise both write
# <dest>.part, and the loser would rename a file the winner already moved. A racer
# that waited finds <dest> published and downloads nothing.
function(ulsp_download_pinned url sha256 dest)
    get_filename_component(_dir "${dest}" DIRECTORY)
    file(MAKE_DIRECTORY "${_dir}")
    file(LOCK "${_dir}" DIRECTORY GUARD FUNCTION)
    if(EXISTS "${dest}")
        return()
    endif()
    # No EXPECTED_HASH: with it a failed transfer is a bare hard error that skips
    # the cleanup below and names neither the URL nor the fix.
    file(DOWNLOAD "${url}" "${dest}.part" STATUS _status TLS_VERIFY ON)
    list(GET _status 0 _code)
    if(NOT _code EQUAL 0)
        file(REMOVE "${dest}.part")
        list(GET _status 1 _why)
        message(FATAL_ERROR "Downloading ${url} failed: ${_why}. Check network access, "
            "or configure with -DULSP_DEPS_OFFLINE=ON against a populated CPM_SOURCE_CACHE.")
    endif()
    file(SHA256 "${dest}.part" _have)
    if(NOT _have STREQUAL sha256)
        file(REMOVE "${dest}.part")
        message(FATAL_ERROR "${url}: sha256 ${_have}, expected ${sha256}. Upstream moved "
            "or re-uploaded the file: review the new content, then update the pin.")
    endif()
    file(RENAME "${dest}.part" "${dest}")
endfunction()

# ulsp_require_license(<name> <source_dir> <license>)
#
# <license> is the file a dependency's sources must carry (a manifest row's
# license) — it doubles as the completeness check on an extracted archive. Empty
# counts as missing: a zero-byte LICENSE ships no license text.
function(ulsp_require_license name source_dir license)
    set(_file "${source_dir}/${license}")
    string(CONCAT _fix "Fix: if ${source_dir} is a cache entry, delete it and "
        "re-configure; if it is a -DCPM_${name}_SOURCE override, point it at a "
        "complete checkout.")
    if(NOT EXISTS "${_file}")
        message(FATAL_ERROR "Dependency '${name}': ${_file} missing. The sources are "
            "incomplete or the pinned license path is wrong. ${_fix}")
    endif()
    file(SIZE "${_file}" _size)
    if(_size EQUAL 0)
        message(FATAL_ERROR "Dependency '${name}': ${_file} is empty, so the license "
            "text would not ship with the code. ${_fix}")
    endif()
endfunction()

# ulsp_extract_license(<name> <file> <from> <to> <out>)
#
# A row whose license is a comment block inside a source (`{extract, from, to}`):
# writes the text from the first <from> through the next <to>, with each line's
# leading ` * ` comment decoration removed, to <out>.
function(ulsp_extract_license name file from to out)
    file(READ "${file}" _text)
    string(FIND "${_text}" "${from}" _start)
    if(_start EQUAL -1)
        message(FATAL_ERROR "Dependency '${name}': license start marker '${from}' not found "
            "in ${file}. The pin moved the notice: fix the row's license.from.")
    endif()
    string(SUBSTRING "${_text}" ${_start} -1 _text)
    string(FIND "${_text}" "${to}" _end)
    if(_end EQUAL -1)
        message(FATAL_ERROR "Dependency '${name}': license end marker '${to}' not found "
            "after '${from}' in ${file}. Fix the row's license.to.")
    endif()
    string(LENGTH "${to}" _to_len)
    math(EXPR _len "${_end} + ${_to_len}")
    string(SUBSTRING "${_text}" 0 ${_len} _text)
    string(REGEX REPLACE "(^|\n)[ \t]*\\*[ ]?" "\\1" _text "${_text}")
    file(WRITE "${out}" "${_text}\n")
endfunction()
