# CMake generated Testfile for 
# Source directory: /home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/tests/engine/cli
# Build directory: /home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/cli
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/cli/engine_cli_smoke[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/cli/engine_cli_verbs_test[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/cli/engine_cli_cache_test[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/cli/engine_cli_args_test[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/cli/engine_cli_hook_hint_test[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/cli/engine_cli_hook_test[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/cli/engine_agent_packs_test[1]_include.cmake")
add_test([=[engine_cli_smoke.version]=] "/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/ulsp" "--version")
set_tests_properties([=[engine_cli_smoke.version]=] PROPERTIES  LABELS "unit" PASS_REGULAR_EXPRESSION "^0.2.1
\$" _BACKTRACE_TRIPLES "/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/tests/engine/cli/CMakeLists.txt;3;add_test;/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/tests/engine/cli/CMakeLists.txt;0;")
