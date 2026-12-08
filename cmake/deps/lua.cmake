# Lua 5.4 (PUC) — the plugin runtime. MIT. Every .c under src/ is library except
# the interpreter and compiler mains (lua.c, luac.c), which are left out.
#
# LUA_USE_POSIX, deliberately not LUA_USE_LINUX: that one adds dlopen, and a plugin
# loading a native module is exactly the external-binary dependency the doctrine
# forbids. `require` of a C module fails instead.
set(_dir "${lua_SOURCE_DIR}/src")
file(GLOB _lua_sources "${_dir}/*.c")
list(REMOVE_ITEM _lua_sources "${_dir}/lua.c" "${_dir}/luac.c")

add_library(vendor_lua STATIC ${_lua_sources})
add_library(vendor::lua ALIAS vendor_lua)

target_include_directories(vendor_lua SYSTEM PUBLIC "${_dir}")
if(UNIX)
    target_compile_definitions(vendor_lua PRIVATE LUA_USE_POSIX)
    target_link_libraries(vendor_lua PUBLIC m)
endif()
target_link_libraries(vendor_lua PRIVATE ulsp_sanitizers)
ulsp_third_party_target(vendor_lua)
