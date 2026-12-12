# The pinned Astro scanner has two implicit zero rows in its named-tag table
# and permits a zero-length custom name backed by a null pointer. Compare only
# nonempty names and derive the lookup bound from the initialized rows.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src_dir}/tag.h")
file(READ "${src_dir}/tag.h" _tag_header)
function(_ulsp_replace_astro_tag before after)
    string(FIND "${_tag_header}" "${before}" _position)
    if(_position EQUAL -1)
        message(FATAL_ERROR "Astro tag.h no longer matches the local patch: ${before}")
    endif()
    string(REPLACE "${before}" "${after}" _patched "${_tag_header}")
    set(_tag_header "${_patched}" PARENT_SCOPE)
endfunction()

_ulsp_replace_astro_tag("TAG_TYPES_BY_TAG_NAME[126]" "TAG_TYPES_BY_TAG_NAME[]")
_ulsp_replace_astro_tag("    for (int i = 0; i < 126; i++) {" [=[
    if (tag_name->size == 0) return CUSTOM;
    for (size_t i = 0; i < sizeof(TAG_TYPES_BY_TAG_NAME) / sizeof(TAG_TYPES_BY_TAG_NAME[0]); i++) {]=])
_ulsp_replace_astro_tag("        if (memcmp(" "        if (self->custom_tag_name.size > 0 && memcmp(")

set(_scanner_dir "${CMAKE_BINARY_DIR}/generated/astro_scanner")
file(CONFIGURE OUTPUT "${_scanner_dir}/tag.h" CONTENT "${_tag_header}" @ONLY)
configure_file("${src_dir}/scanner.c" "${_scanner_dir}/scanner.c" COPYONLY)
