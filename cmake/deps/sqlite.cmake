# SQLite amalgamation — the backend of `ulsp export --sqlite` only (plan 101
# slice 21, F12; ADR 0011 amendment). Public domain ("blessing"). An export for
# ad-hoc SQL, never a source of truth and never on a query path (spec §2):
# scripts/lint/sqlite-boundary.ts keeps every sqlite3 call in engine/src/export/.
add_library(vendor_sqlite STATIC "${sqlite_SOURCE_DIR}/sqlite3.c")
add_library(vendor::sqlite ALIAS vendor_sqlite)

target_include_directories(vendor_sqlite SYSTEM PUBLIC "${sqlite_SOURCE_DIR}")
# One writer thread, no extensions loaded from disk, no deprecated APIs.
target_compile_definitions(vendor_sqlite PRIVATE
    SQLITE_THREADSAFE=0
    SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_OMIT_DEPRECATED
    SQLITE_DEFAULT_MEMSTATUS=0
    SQLITE_DQS=0)
target_link_libraries(vendor_sqlite PRIVATE ulsp_sanitizers)
ulsp_third_party_target(vendor_sqlite)
