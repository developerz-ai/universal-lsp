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
    LINK    ulsp::index ulsp::analysis)
target_compile_definitions(plugins_golden_test PRIVATE
    ULSP_PLUGINS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}")

ulsp_add_test(plugins_languages_doc_test
    SOURCES languages_doc_test.cpp
    LINK    ulsp::engine ulsp::analysis)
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

# plugins_third_party_test: a plugin kept outside the official tree and the
# docs examples, loaded from third_party/ exactly as an integrator would.
ulsp_add_test(plugins_third_party_test
    SOURCES third_party_plugin_test.cpp
    LINK    ulsp::engine ulsp::analysis)
target_compile_definitions(plugins_third_party_test PRIVATE
    ULSP_THIRD_PARTY_PLUGIN="${PROJECT_SOURCE_DIR}/third_party/example_plugin")
