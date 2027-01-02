# What tools/list declares is what a call is checked against.
ulsp_add_test(engine_mcp_args_test
    SOURCES tool_args_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_mcp_server_test
    SOURCES mcp_server_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

# The code tools (plan 101 slice 13) on the polyglot fixture, through a real
# McpServer. Goldens live in fixtures/ (ULSP_UPDATE_GOLDEN=1 rewrites them).
set(_polyglot "${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot")
set(_goldens "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
# One a line, by name: what two branches add meets in no line.
set(_suites
    absent_file
    agent
    base_names
    before_a_name
    block_heads
    budget
    call_sites
    class_body_rename
    code_halves
    conformance
    dedup
    edit_extent
    elixir_clauses
    elixir_modules
    explore
    explore_order
    extensions
    federation
    fixed_name
    framework_rename
    fresh
    given_anew
    guesses
    handed_out_rename
    hostile
    impact
    import_rename
    indent
    keep
    known_places
    late
    memory
    module_rename
    module_uses
    move_closed
    move_disk
    move_doubt
    move_fidelity
    move_mentions
    move_names
    move_outcome
    move_path_users
    move_paths
    move_python
    move_python_open
    move_refusals
    move_script
    move_split
    move_stopped
    named_file
    naming
    new_name
    next
    other_case
    overrides
    own_file
    paging
    passed_over
    presumed
    qualified_rename
    quoted_rename
    rails_rename
    rank_lower
    reopened
    rename_rounds
    go_embedded
    rival_members
    rival_outside
    rival_scopes
    rival_types
    root
    rust_rename
    same_name_rename
    short_attribute
    struct_key_rename
    taken_far
    taken_kept
    taken_name
    taken_package
    tools
    trusted_rename
    type_rename
    unfinished
    unread_file
    unsaid_owner
    unseen_write
    verdicts
    whole_answers
    wide_base
    wide_rename
    write
    write_guard
    write_turns
    zero
)
if(NOT WIN32) # the modes of a directory
    list(APPEND _suites unreadable)
endif()
foreach(suite IN LISTS _suites)
    ulsp_add_test(engine_mcp_${suite}_test
        SOURCES mcp_${suite}_test.cpp
        LINK    ulsp::index
        LABELS  concurrency)
    target_compile_definitions(engine_mcp_${suite}_test PRIVATE
        ULSP_POLYGLOT_FIXTURE="${_polyglot}" ULSP_CLI_GOLDEN="${_goldens}")
endforeach()
# Require both named regressions to run, not just a successful GTest process.
# Keep the binary's suite prefix so shards build it before running this wrapper.
target_sources(engine_mcp_agent_test PRIVATE mcp_change_coverage_test.cpp)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/change-coverage-$<CONFIG>.cmake" CONTENT [=[
set(cases OversizedTestsAreSelectedOrNamed ExportTransitionsAreSignatureChanges)
list(TRANSFORM cases PREPEND "ChangeCoverage.")
list(JOIN cases ":" filter)
execute_process(COMMAND "${test_binary}" "--gtest_filter=${filter}" --gtest_color=no
    RESULT_VARIABLE status OUTPUT_VARIABLE transcript ERROR_VARIABLE errors)
message("${transcript}${errors}")
if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Change coverage cases failed: ${status}")
endif()
foreach(case IN LISTS cases)
    string(REPLACE "." "\\." case "${case}")
    if(NOT transcript MATCHES "(^|\n)\\[ +OK +\\] ${case} [(]")
        message(FATAL_ERROR "Change coverage case ${case} did not run and pass")
    endif()
endforeach()
]=])
add_test(NAME engine_mcp_agent_test.ulsp_18_change_coverage COMMAND ${CMAKE_COMMAND}
    -Dtest_binary=$<TARGET_FILE:engine_mcp_agent_test>
    -P "${CMAKE_CURRENT_BINARY_DIR}/change-coverage-$<CONFIG>.cmake")
set_tests_properties(engine_mcp_agent_test.ulsp_18_change_coverage PROPERTIES LABELS concurrency)
target_include_directories(engine_mcp_write_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_include_directories(engine_mcp_wide_rename_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_include_directories(engine_mcp_budget_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_include_directories(engine_mcp_move_outcome_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_include_directories(engine_mcp_move_stopped_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_include_directories(engine_mcp_qualified_rename_test PRIVATE
    ${PROJECT_SOURCE_DIR}/engine/src)

# ADR 0023 end to end: sessions built by the daemon's own front-end, so each
# call is queued under the workspace it names.
ulsp_add_test(engine_mcp_fairness_test
    SOURCES mcp_fairness_test.cpp
    LINK    ulsp::daemon
    LABELS  concurrency)
target_compile_definitions(engine_mcp_fairness_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${_polyglot}" ULSP_CLI_GOLDEN="${_goldens}")

# What a session starts by itself, before its first question.
ulsp_add_test(engine_mcp_update_test
    SOURCES mcp_update_test.cpp
    LINK    ulsp::daemon
    LABELS  concurrency)
target_compile_definitions(engine_mcp_update_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${_polyglot}" ULSP_CLI_GOLDEN="${_goldens}")

ulsp_add_test(engine_mcp_dz_format_test
    SOURCES dz_format_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_mcp_dz_format_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${_polyglot}" ULSP_CLI_GOLDEN="${_goldens}")

ulsp_add_test(engine_mcp_structural_test
    SOURCES structural_test.cpp
    LINK    ulsp::index)

ulsp_add_test(engine_mcp_mutation_test
    SOURCES mcp_mutation_uses_test.cpp mcp_mutation_targets_test.cpp
            mcp_mutation_hooks_test.cpp mutation_lsp_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_mcp_mutation_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${_polyglot}" ULSP_CLI_GOLDEN="${_goldens}")
target_include_directories(engine_mcp_mutation_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
# Also expose the complete issue 562 matrix as one rehearsal.
# Keep the binary's suite prefix: shards must build it before running this wrapper.
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/mutation-matrix-$<CONFIG>.cmake" CONTENT [=[
set(safety
    IncludedCStatic IncludedCStaticFromCpp TokenPaste MacroMember SwiftProjection SwiftBacking
    SwiftState SwiftBinding PythonStub PythonEntryPoint PythonPatch PythonCast PythonBound
    UnrelatedPythonStubAndString UnrelatedTokenPaste
    GoPackageCollision GoOtherPackage GoExportLoss GoInitDestinationWithoutCollision
    GoUnicodeExportLoss GoUnicodeExportPreserved GoAstralExportLoss GoTitlecaseIsNotExported
    ModuleLocalInterfaceWithGlobalAugmentation QualifiedAttribute GenericAttribute
    GdscriptOverride ObjcMessage GlobalAugmentation GlobalAugmentationMember
    UnrelatedGlobalAugmentationMember ElixirSpecAlias ElixirMacroAlias DartExtension
    GraphqlExtension ClojureExtendType CppSpecialization
    GodotReady GodotReadyDestination GodotOrdinaryReady ElixirInit ElixirHandleCall
    ElixirOrdinaryInit ElixirInitDestination ErlangInit ErlangHandleCall ErlangOrdinaryHandleCall
    ErlangHandleCallDestination HaskellInstanceMethod HaskellOrdinaryShow SwiftDescription
    SwiftOrdinaryDescription SwiftInitDestination RPrintMethod ROrdinaryPrintSpelling ZigBuild
    ZigOrdinaryBuild JavaReadObject JavaOrdinaryReadObject JavaReadObjectDestination
    TypescriptConstructorDestination TypescriptOrdinaryConstructorDestination
    GodotSpacedReady GodotSpacedReadyDestination GodotSpacedOrdinaryReadyDestination
    SwiftMultilineDescription SwiftMultilineDescriptionDestination SwiftOrdinaryDescriptionDestination
    RSpacedPrintMethod RMultilinePrintMethod RSpacedPrintMethodDestination
    ROrdinaryPrintSpellingDestination JavaMultilineReadObject JavaMultilineReadObjectDestination
    JavaInheritedReadObject JavaInheritedReadObjectDestination JavaOrdinaryReadObjectDestination
    JavaInheritedOrdinaryReadObjectDestination CancelledJavaHookParseRefuses
    SwiftProjectionOtherFile PythonCommentedEntryPoint
    SwiftBackingOtherFile PythonCommentedGuiEntryPoint PythonCommentedPluginEntryPoint
    MutationFamilyReadsAndParsesFileOnce CsharpMethodNeedsNoMutationEvidenceReads
    CsharpTypeSkipsUnrelatedEvidenceParsing ModuleLocalMemberWithGlobalAugmentation
    SelectedGlobalAugmentationStillRefuses SelectedGlobalAugmentationMemberStillRefuses
    ElixirAliasEvidenceReadsEachFileOnce
    JavaIndirectSerializable JavaIndirectSerializableDestination SwiftExtensionConformance
    SwiftCrossFileConformance SwiftCrossFileConformanceDestination
    SwiftInheritedDescription SwiftCrossFileInheritedDescription SwiftInheritedDescriptionDestination
    SwiftUnknownSupertypeDescription SwiftUnrelatedInheritedDescription
    SwiftIndirectExtensionDescription SwiftIndirectExtensionDescriptionDestination
    SwiftEvidenceNeedsNoParsing SwiftOrdinaryLoad)
set(lsp RefusesSavedRuntimeHook ChecksDestinationInOpenClass OrdinaryMethodReturnsExactEdit
    RefusesPythonEntryPoint)
if(write_targets)
    set(safety WriteTargetTypescript WriteTargetTypescriptStrictBindings
        WriteTargetTypescriptDefaultReexport WriteTargetRust
        WriteTargetJava WriteTargetJavaFilename WriteTargetCsharp WriteTargetQualifiedDelete)
    set(lsp WriteTargetLiveBinding WriteTargetLiveJavaFilename WriteTargetLocalRustEdition
        WriteTargetLocalCsharpVerbatim CsharpAnonymousObjectLocalRename)
endif()
list(TRANSFORM safety PREPEND "MutationSafety.")
list(TRANSFORM lsp PREPEND "MutationLsp.")
set(cases ${safety} ${lsp})
list(JOIN cases ":" filter)
execute_process(COMMAND "${test_binary}" "--gtest_filter=${filter}" --gtest_color=no
    RESULT_VARIABLE status OUTPUT_VARIABLE transcript ERROR_VARIABLE errors)
message("${transcript}${errors}")
foreach(case IN LISTS cases)
    string(FIND "${transcript}" "[       OK ] ${case} (" passed)
    if(passed EQUAL -1)
        message(SEND_ERROR "Mutation case did not pass: ${case}")
    endif()
endforeach()
if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Mutation test executable returned ${status}")
endif()
]=])
add_test(NAME engine_mcp_mutation_test.ulsp_18_mutation_safety COMMAND ${CMAKE_COMMAND}
    -Dtest_binary=$<TARGET_FILE:engine_mcp_mutation_test>
    -P "${CMAKE_CURRENT_BINARY_DIR}/mutation-matrix-$<CONFIG>.cmake")
set_tests_properties(engine_mcp_mutation_test.ulsp_18_mutation_safety PROPERTIES
    LABELS "integration;concurrency")
add_test(NAME engine_mcp_mutation_test.ulsp_18_write_targets COMMAND ${CMAKE_COMMAND}
    -Dtest_binary=$<TARGET_FILE:engine_mcp_mutation_test> -Dwrite_targets=ON
    -P "${CMAKE_CURRENT_BINARY_DIR}/mutation-matrix-$<CONFIG>.cmake")
set_tests_properties(engine_mcp_mutation_test.ulsp_18_write_targets PROPERTIES
    LABELS "integration;concurrency")

# Shard 1 runs this bare CTest rehearsal. Its build must include every binary it launches.
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/move_fidelity.ready"
    COMMAND ${CMAKE_COMMAND} -E touch "${CMAKE_CURRENT_BINARY_DIR}/move_fidelity.ready"
    DEPENDS engine_mcp_move_path_users_test engine_mcp_move_names_test
            engine_mcp_move_fidelity_test)
add_custom_target(move_fidelity_binaries ALL
    DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/move_fidelity.ready")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/move-fidelity-$<CONFIG>.cmake" CONTENT [=[
function(must_pass binary case)
    execute_process(COMMAND "${binary}" "--gtest_filter=${case}" --gtest_color=no
        RESULT_VARIABLE status OUTPUT_VARIABLE transcript ERROR_VARIABLE errors)
    message("${transcript}${errors}")
    string(FIND "${transcript}" "[       OK ] ${case} (" passed)
    if(NOT status STREQUAL "0" OR passed EQUAL -1)
        message(SEND_ERROR "Move case did not pass: ${case} (${status})")
    endif()
endfunction()
must_pass("${paths}" MovePathUsers.ExplicitPathsFollowTheMove)
must_pass("${paths}" MovePathUsers.RelevantShellSyntaxBlocksTheMove)
must_pass("${paths}" MovePathUsers.CustomExtendsTargetMoves)
must_pass("${paths}" MovePathUsers.RelevantUnsupportedPathSyntaxBlocksWrites)
must_pass("${paths}" MovePathUsers.DestinationCannotShadowAnUnchangedReference)
must_pass("${names}" EngineMcpMoveRead.ImportsThatEscapeALetter)
must_pass("${fidelity}" MoveFidelity.StationaryHardLinkBlocksAllWrites)
must_pass("${fidelity}" MoveFidelity.LateStationaryHardLinkRollsBack)
must_pass("${fidelity}" MoveFidelity.CleanupFaultLeavesBothNamesUntilRetry)
]=])
add_test(NAME ulsp_18_move_fidelity COMMAND ${CMAKE_COMMAND}
    -Dpaths=$<TARGET_FILE:engine_mcp_move_path_users_test>
    -Dnames=$<TARGET_FILE:engine_mcp_move_names_test>
    -Dfidelity=$<TARGET_FILE:engine_mcp_move_fidelity_test>
    -P "${CMAKE_CURRENT_BINARY_DIR}/move-fidelity-$<CONFIG>.cmake")
set_tests_properties(ulsp_18_move_fidelity PROPERTIES LABELS "integration;concurrency")

# The built binary over stdio: `ulsp init`, then `ulsp serve --mcp --no-daemon`
# with scripted requests (explore, impact, a bad call), checked end to end.
add_test(NAME engine_mcp_stdio_e2e
    COMMAND ${CMAKE_COMMAND}
        -DULSP=$<TARGET_FILE:ulsp>
        -DFIXTURE=${_polyglot}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/e2e
        -P ${CMAKE_CURRENT_SOURCE_DIR}/stdio_e2e.cmake)
set_tests_properties(engine_mcp_stdio_e2e PROPERTIES LABELS "integration")

# Tool latency on a real index (not a ctest: timing in a debug or sanitizer
# build means nothing). From an optimised build, after `ulsp init <root>`:
#   engine_mcp_bench <root> [samples]
add_executable(engine_mcp_bench mcp_bench.cpp)
target_link_libraries(engine_mcp_bench PRIVATE ulsp::index ulsp_warnings ulsp_sanitizers)
# None asked for is refused, before the root is looked at: it has no slowest call.
add_test(NAME engine_mcp_bench.no_sample COMMAND engine_mcp_bench nowhere 0)
set_tests_properties(engine_mcp_bench.no_sample PROPERTIES
    PASS_REGULAR_EXPRESSION "samples is '0', not a whole number above 0"
    LABELS "unit")

# The same questions to two builds, what each answers and what that costs (not a ctest):
#   engine_mcp_replay <root> <calls> <answers> [passes]
add_executable(engine_mcp_replay replay_bench.cpp)
target_link_libraries(engine_mcp_replay PRIVATE ulsp::index ulsp_warnings ulsp_sanitizers)

# What would leave two builds the same empty answers is refused, before the root is looked at.
function(replay_refuses name why)
    add_test(NAME engine_mcp_replay.${name} COMMAND engine_mcp_replay nowhere ${ARGN})
    set_tests_properties(engine_mcp_replay.${name} PROPERTIES
        PASS_REGULAR_EXPRESSION "${why}"
        LABELS "unit")
endfunction()
set(_blank "${CMAKE_CURRENT_BINARY_DIR}/blank.calls")
file(WRITE "${_blank}" "\n")
replay_refuses(no_file "none.calls cannot be read" none.calls none.answers)
replay_refuses(no_call "blank.calls has no call in it" "${_blank}" none.answers)
replay_refuses(no_pass "passes is '0'" "${_blank}" none.answers 0)
replay_refuses(negative_passes "passes is '-1'" "${_blank}" none.answers -1)

# What the literal prefilter and the single parse per file buy (not a ctest):
#   engine_structural_bench <root> <lang> <ext> <pattern> [inside-rule] [rounds]
add_executable(engine_structural_bench structural_bench.cpp)
target_link_libraries(engine_structural_bench PRIVATE ulsp::index ulsp_warnings ulsp_sanitizers)
