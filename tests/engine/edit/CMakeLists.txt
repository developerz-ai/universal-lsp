# The write tools' file replacement (edit::atomic_write, replace_files) on a real filesystem.
ulsp_add_test(engine_atomic_write_test
    SOURCES atomic_write_test.cpp durability_test.cpp replace_files_test.cpp staging_test.cpp
    LINK    ulsp::index
    ISOLATED "its tests set the umask, two limits and the signal of one")
target_include_directories(engine_atomic_write_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# Files that move, with the edits of who names them.
ulsp_add_test(engine_move_files_test
    SOURCES bare_disk_test.cpp killed_move_test.cpp move_files_test.cpp move_open_files_test.cpp
            moved_directory_access_test.cpp python_roots_test.cpp stopped_stagings_test.cpp
            taken_meanwhile_test.cpp written_in_steps_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_move_files_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# The plan of a move, of an index alone.
if(NOT WIN32) # symbolic links
    ulsp_add_test(engine_move_plan_test
        SOURCES move_plan_test.cpp
        LINK    ulsp::index)
    target_compile_definitions(engine_move_plan_test PRIVATE
        ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot")
endif()

# What an edit does to the definitions it is not about (edit::harm): texts alone.
ulsp_add_test(engine_definition_guard_test
    SOURCES definition_guard_test.cpp
    LINK    ulsp::index)
