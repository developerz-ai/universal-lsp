# CMake generated Testfile for 
# Source directory: /home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/tests/engine/mcp
# Build directory: /home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_server_test[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_server_test_labels.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_tools_test[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_tools_test_labels.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_conformance_test[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_conformance_test_labels.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_budget_test[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_budget_test_labels.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_write_test[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_write_test_labels.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_memory_test[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_memory_test_labels.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_dz_format_test[1]_include.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_dz_format_test_labels.cmake")
include("/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/engine_mcp_structural_test[1]_include.cmake")
add_test([=[engine_mcp_stdio_e2e]=] "/usr/bin/cmake" "-DULSP=/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/ulsp" "-DFIXTURE=/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/tests/engine/mcp/../fixtures/polyglot" "-DWORK_DIR=/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/build_test/tests/engine/mcp/e2e" "-P" "/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/tests/engine/mcp/stdio_e2e.cmake")
set_tests_properties([=[engine_mcp_stdio_e2e]=] PROPERTIES  LABELS "integration" _BACKTRACE_TRIPLES "/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/tests/engine/mcp/CMakeLists.txt;32;add_test;/home/dz-agent/workspace-ai/developerz-ai/developerz-ai/universal-lsp/tests/engine/mcp/CMakeLists.txt;0;")
