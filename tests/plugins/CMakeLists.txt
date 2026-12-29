# plugins_official_test: every official plugin loads and every query it ships
# compiles against its grammar.
# plugins_golden_test: per-language samples under tests/plugins/<lang>/, their
# outline, FileFacts and resolved edges against a checked-in `.golden`.
# plugins_half_typed_test: the same samples with a part missing, as an editor sends them.
# plugins_kinds_test: the kind and qualified name of every construct of every deep
# language, stated in the samples of kinds/ themselves.
# plugins_language_table_test: the table the build makes of the plugins, and every
# extractor version read from it, against the plugins loaded.
# plugins_languages_doc_test: docs/plugins/languages.md is generated from the
# registry; this is its --check.

ulsp_add_test(plugins_official_test
    LISTED_CASES
    SOURCES official_plugins_test.cpp
    LINK    ulsp::engine ulsp::analysis)

ulsp_add_test(plugins_language_table_test
    SOURCES language_table_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(plugins_golden_test
    LISTED_CASES
    SOURCES golden_test.cpp
    LINK    ulsp::index ulsp::analysis)
target_compile_definitions(plugins_golden_test PRIVATE
    ULSP_PLUGINS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}")

ulsp_add_test(plugins_half_typed_test
    LISTED_CASES
    SOURCES half_typed_test.cpp
    LINK    ulsp::analysis)
target_compile_definitions(plugins_half_typed_test PRIVATE
    ULSP_PLUGIN_SAMPLES="${CMAKE_CURRENT_SOURCE_DIR}")

ulsp_add_test(plugins_kinds_test
    SOURCES kinds_test.cpp
    LINK    ulsp::analysis)
target_compile_definitions(plugins_kinds_test PRIVATE
    ULSP_KIND_SAMPLES="${CMAKE_CURRENT_SOURCE_DIR}/kinds"
    ULSP_PLUGIN_SAMPLES="${CMAKE_CURRENT_SOURCE_DIR}"
    ULSP_KINDS_DOC="${PROJECT_SOURCE_DIR}/docs/plugins/kinds.md")

ulsp_add_test(plugins_languages_doc_test
    SOURCES languages_doc_test.cpp
    LINK    ulsp::index ulsp::analysis)
target_compile_definitions(plugins_languages_doc_test PRIVATE
    ULSP_LANGUAGES_DOC="${PROJECT_SOURCE_DIR}/docs/plugins/languages.md")

# plugins_community_test: the example community plugins under
# docs/plugins/examples/ load from a directory, beside the official ones, and
# extract through their own rules.
ulsp_add_test(plugins_community_test
    SOURCES community_plugins_test.cpp
    LINK    ulsp::engine ulsp::analysis)
target_compile_definitions(plugins_community_test PRIVATE
    ULSP_PLUGIN_EXAMPLES="${PROJECT_SOURCE_DIR}/docs/plugins/examples")
