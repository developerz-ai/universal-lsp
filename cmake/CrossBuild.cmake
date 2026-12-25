# The build runs two programs it has just built (ulsp_language_table and ulsp_analyze_queries,
# analysis/CMakeLists.txt).
# In a cross build CMake runs it through CMAKE_CROSSCOMPILING_EMULATOR; without one it
# looks for a program of each name on the PATH: none, or another checkout's, with the
# other checkout's plugins in its table.
if(CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
    message(FATAL_ERROR
        "This is a cross build, and the build has to run ulsp_language_table and "
        "ulsp_analyze_queries, which it compiles for the target.\n"
        "Fix: set CMAKE_CROSSCOMPILING_EMULATOR to a program that runs the target's "
        "binaries (qemu-aarch64), or build on the target.")
endif()
