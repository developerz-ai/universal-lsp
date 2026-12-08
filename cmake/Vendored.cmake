# Vendored third-party code under third_party/ — pinned in third_party/manifest.json,
# fetched by scripts/vendor/sync.ts at dev time, compiled in from the checkout. The
# build never touches the network: a static binary with no runtime fetch is the
# product (docs/spec.md, "no external processes").
#
# Warnings are OFF for vendored targets only, by two mechanisms that never reach our
# own code: SYSTEM include directories (their headers stay quiet inside our TUs) and
# a per-target `-w` on targets that compile only their sources. Our targets keep
# `ulsp_warnings` and -Werror untouched (docs/standards/code-style.md).

set(ULSP_THIRD_PARTY "${PROJECT_SOURCE_DIR}/third_party")

# Marks a target as compiling vendored sources only. Never call this on a target
# that compiles a file we wrote — that would be a new warning suppression.
function(ulsp_vendored_target target)
    get_target_property(_type ${target} TYPE)
    if(NOT _type STREQUAL "INTERFACE_LIBRARY")
        target_compile_options(${target} PRIVATE -w)
    endif()
endfunction()

find_package(Threads REQUIRED)

include(deps/tree-sitter)
include(deps/xxhash)
include(deps/yyjson)
include(deps/unordered-dense)
include(deps/lua)
include(deps/asio)
include(deps/mimalloc)
include(deps/mbedtls)
include(deps/monocypher)
include(deps/tinf)
include(Grammars)
