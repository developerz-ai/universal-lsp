# plugins_official_test: every official plugin loads and every query it ships
# compiles against its grammar; the plugin tables and queries agree.
# plugins_golden_test: per-language samples under tests/plugins/<lang>/, their
# outline, FileFacts and resolved edges against a checked-in `.golden`.
# plugins_languages_doc_test: docs/plugins/languages.md is generated from the
# registry; this is its --check.

ulsp_add_test(plugins_official_test
    SOURCES official_plugins_test.cpp
    LINK    ulsp::engine ulsp::analysis)

ulsp_add_test(plugins_golden_test
    SOURCES golden_test.cpp
    LINK    ulsp::engine ulsp::analysis)
target_compile_definitions(plugins_golden_test PRIVATE
    ULSP_PLUGINS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}")

ulsp_add_test(plugins_languages_doc_test
    SOURCES languages_doc_test.cpp
    LINK    ulsp::engine ulsp::analysis)
target_compile_definitions(plugins_languages_doc_test PRIVATE
    ULSP_LANGUAGES_DOC="${PROJECT_SOURCE_DIR}/docs/plugins/languages.md")
