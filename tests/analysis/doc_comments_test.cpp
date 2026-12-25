// The doc of a definition: one rule for every language, the comment that ends on the line
// above it (extract/doc_comments.hpp), and one way to read it (extract/doc_text.hpp).
#include "analysis/extract/doc_text.hpp"
#include "analysis/extract/file_facts.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;

/// `name=doc` of each definition of `text`, `|` between; the name alone without one.
std::string docs(std::string_view language, const std::string& text) {
    const auto facts = test::extract(language, text);
    std::string out;
    for (std::size_t i = 0; i < facts.defs.size(); ++i) {
        const auto span = facts.defs.doc[i];
        const auto doc = extract::doc_text(
            std::string_view(text).substr(span.begin, span.end - span.begin), facts.language);
        out += (out.empty() ? "" : "|") + std::string(facts.str(facts.defs.name[i])) +
               (doc.empty() ? "" : "=" + doc);
    }
    return out;
}

struct Case {
    std::string_view language;
    std::string_view text;
    std::string_view expected;
};

void PrintTo(const Case& c, std::ostream* out) {
    *out << c.language << ": " << c.text;
}

class DocComments : public testing::TestWithParam<Case> {};

TEST_P(DocComments, AreTheCommentRightAbove) {
    EXPECT_EQ(docs(GetParam().language, std::string(GetParam().text)), GetParam().expected);
}

INSTANTIATE_TEST_SUITE_P(
    Languages, DocComments,
    testing::Values(
        Case{"rust", "/// Opens it.\n/// Twice.\n#[inline]\n#[must_use]\npub fn open() {}\n",
             "open=Opens it.\nTwice."},
        Case{"rust",
             "pub struct Lid;\nimpl Lid {\n    /// Shuts it.\n    pub fn shut(&self) {}\n}\n",
             "Lid|shut=Shuts it."},
        Case{"rust", "pub enum Lid {\n    /// Up.\n    Open,\n    Shut,\n}\n", "Lid|Open=Up.|Shut"},
        Case{"java",
             "/**\n * A lid.\n *\n * @since 2\n */\n@Deprecated\npublic class Lid {\n"
             "  /** Opens it. */\n  @Override\n  public void open() {}\n}\n",
             "Lid=A lid.\n\n@since 2|open=Opens it."},
        Case{"kotlin", "/** A lid. */\nclass Lid {\n    // Opens it.\n    fun open() {}\n}\n",
             "Lid=A lid.|open=Opens it."},
        Case{"c", "/* Opens it. */\nint open_lid(void) { return 1; }\n", "open_lid=Opens it."},
        Case{"c", "/* A lid. */\ntypedef struct {\n  int up;\n} lid_t;\n", "lid_t=A lid.|up"},
        Case{"cpp",
             "/// A lid.\ntemplate <class T,\n          class U>\nclass Lid {\npublic:\n"
             "    /// Opens it.\n    [[nodiscard]] int open() { return 1; }\n"
             "    int up; ///< Not of the next.\n    int down;\n};\n",
             "Lid=A lid.|open=Opens it.|up|down"},
        Case{"csharp",
             "/// <summary>A lid.</summary>\n[Serializable]\npublic class Lid {\n"
             "  // Opens it.\n  [Obsolete]\n  public void Open() {}\n}\n",
             "Lid=A lid.|Open=Opens it."},
        Case{"php",
             "<?php\n/** A lid. */\n#[Attribute]\nfinal class Lid {\n  /** Opens it. */\n"
             "  public function open() {}\n}\n",
             "Lid=A lid.|open=Opens it."},
        Case{"swift",
             "/// A lid.\n@objc\npublic class Lid {\n    /// Opens it.\n"
             "    @discardableResult\n    public func open() -> Int { 1 }\n}\n",
             "Lid=A lid.|open=Opens it."},
        Case{"go",
             "package p\n\n// Lid is one.\ntype Lid struct {\n\t// Up says so.\n\tUp bool\n}\n\n"
             "// Open opens it.\nfunc (l *Lid) Open() {}\n\nconst (\n\t// A is one.\n\tA = 1\n\tB "
             "= 2\n)\n",
             "Lid=Lid is one.|Up=Up says so.|Open=Open opens it.|A=A is one.|B"},
        Case{"ruby",
             "# A lid.\nclass Lid\n  # Opens it.\n  # Twice.\n  def open\n  end\n\n  def shut\n  "
             "end\nend\n",
             "Lid=A lid.|open=Opens it.\nTwice.|shut"},
        Case{"typescript",
             "/** A lid. */\n@frozen\nexport default class Lid {\n  /** Opens it. */\n  open() "
             "{}\n}\n"
             "// How many.\nexport const COUNT = 1;\n",
             "Lid=A lid.|open=Opens it.|COUNT=How many."},
        Case{"python",
             "# Not the docstring.\ndef open():\n    \"\"\"Opens it.\"\"\"\n\n\n# Shuts it.\n"
             "@cached\ndef shut():\n    pass\n",
             "open=Opens it.|shut=Shuts it."},
        Case{"elixir",
             "defmodule Lid do\n  @moduledoc \"\"\"\n  A lid.\n  \"\"\"\n\n  @doc \"Opens it.\"\n"
             "  @spec open(atom) :: atom\n  def open(x), do: x\n\n  @doc false\n"
             "  def shut(x), do: x\n\n  # Locks it.\n  def lock(x), do: x\nend\n",
             "Lid=A lid.|open=Opens it.|shut|lock=Locks it."},
        Case{"lua", "-- Opens it.\nlocal function open() end\n", "open=Opens it."}));

INSTANTIATE_TEST_SUITE_P(
    NoDoc, DocComments,
    testing::Values(
        Case{"rust", "// A blank line below.\n\nfn open() {}\n", "open"},
        Case{"rust", "//! The file.\nfn open() {}\n", "open"},
        Case{"rust", "fn shut() {} // Shuts it.\nfn open() {}\n", "shut|open"},
        Case{"rust", "// let lid = up();\n// open(lid);\nfn open() {}\n", "open"},
        Case{"c", "/* Copyright 2024 The Authors. */\nint open_lid(void);\n", "open_lid"},
        Case{"ruby", "#!/usr/bin/env ruby\n# SPDX-License-Identifier: MIT\ndef open\nend\n",
             "open"},
        Case{"cpp", "// ---------\nint open();\n", "open"},
        Case{"cpp", "// ---------\n// Lids\n// ---------\nint open();\n", "open"},
        Case{"cpp", "//===== Lids =====\nint open();\n", "open"},
        Case{"typescript", "const a = 1; /* of a */\nfunction open() {}\n", "a|open"},
        // The last of several has no claim to what is said of the first.
        Case{"python",
             "class Lid:\n    # Opens it.\n    def open(self): pass\n    def shut(self): pass\n",
             "Lid|open=Opens it.|shut"},
        Case{"java", "/** A lid. */ class Lid { void open() {} }\n", "Lid|open"}));

INSTANTIATE_TEST_SUITE_P(
    TheBlock, DocComments,
    testing::Values(Case{"rust", "// Lids.\n/// Opens it.\nfn open() {}\n", "open=Opens it."},
                    Case{"c", "/* Opens it. */\n/* Twice. */\nint open_lid(void);\n",
                         "open_lid=Opens it.\nTwice."},
                    Case{"cpp", "// ---------\n// Opens it.\nint open();\n", "open=Opens it."},
                    Case{"java", "/* Before. */\n/** Opens it. */\nclass Open {}\n",
                         "Open=Opens it."},
                    Case{"c", "/* The Lid library. */\n\n/* Opens it. */\nint open_lid(void);\n",
                         "open_lid=Opens it."}));

INSTANTIATE_TEST_SUITE_P(
    EasilyMissed, DocComments,
    testing::Values(
        Case{"rust", "/// Opens it.\n#[inline] fn open() {}\n", "open=Opens it."},
        Case{"rust", "/// Same as open(lid);\nfn open() {}\n", "open=Same as open(lid);"},
        Case{"rust", "/// Opens it.\n///\n/// ### Never\n/// Twice.\nfn open() {}\n",
             "open=Opens it.\n\n### Never\nTwice."},
        Case{"python", "# Counts license keys.\ndef count(): pass\n", "count=Counts license keys."},
        Case{
            "lua",
            "--- Opens it.\n---@param lid table\n---@return number\nlocal function open(lid) end\n",
            "open=Opens it.\n@param lid table\n@return number"},
        Case{"elixir",
             "defmodule Lid do\n  @doc \"Opens it.\"\n  @spec open(atom) :: {:ok, atom}\n"
             "  def open(x), do: x\n\n  @doc \"Shuts it.\"\n  @spec shut(atom) :: %{\n"
             "          up: atom\n        }\n  def shut(x), do: x\nend\n",
             "Lid|open=Opens it.|shut=Shuts it."},
        Case{"ruby", "# frozen_string_literal: true\nclass Lid\nend\n", "Lid"},
        Case{"ruby", "# Lids: how they open.\nclass Lid\nend\n", "Lid=Lids: how they open."},
        Case{"cpp", "struct Lid {\n  int up;\n  ///< Said of up.\n  int down;\n};\n",
             "Lid|up|down"},
        Case{"csharp", "///<summary>A lid.</summary>\nclass Lid {}\n", "Lid=A lid."}));

TEST(DocText, IsWhatACommentSaysWithoutItsMarks) {
    const std::vector<std::pair<std::string_view, std::string_view>> cases{
        {"/// Says so.\n///\n/// - a\n/// # Panics", "Says so.\n\n- a\n# Panics"},
        {"/**\n * Says so.\n * *Now.*\n */", "Says so.\n*Now.*"},
        {"/** Says so. */", "Says so."},
        {"/*! Says so. */", "Says so."},
        {"//! Says so.", "Says so."},
        {"# Says so.\n#\n# Now.", "Says so.\n\nNow."},
        {"-- | Says so.\n-- Now.", "Says so.\nNow."},
        {"--[[ Says so. ]]", "Says so."},
        {"(** Says so. *)", "Says so."},
        {"{- Says so. -}", "Says so."},
        {";; Says so.", "Says so."},
        {"%% Says so.", "Says so."},
        {"<!-- Says so. -->", "Says so."},
        {"/// <summary>Opens the <see cref=\"Store\"/> file.</summary>\n"
         "/// <param name=\"path\">where</param>",
         "Opens the Store file.\npath where"},
        {"/// <param name=\"path\"><see langword=\"null\"/> to skip.</param>",
         "path null to skip."},
        {"/// Skips <see langword=\"null\"/> (or nothing).", "Skips null (or nothing)."},
        {"/// <paramref name=\"id\"/><see langword=\"null\"/>", "id null"},
        {"///<summary>A lid.</summary>", "A lid."},
        {"/// <summary>\n/// Opens it.\n/// </summary>", "Opens it."},
        {"/// <summary>\n/// Opens the <see cref=\"Store\"/> file.\n/// </summary>\n"
         "/// <list type=\"bullet\">\n/// <item><description>An <paramref "
         "name=\"id\"/>.</description></item>\n"
         "/// </list>",
         "Opens the Store file.\nAn id."},
        {"/// <code language=\"csharp\">x</code>\n/// Returns a <see cref=\"Foo\"/>",
         "x\nReturns a Foo"},
        {"/// Uses <c>Vec<T></c> and a < b.", "Uses Vec<T> and a < b."},
        {"\"\"\"Says so.\n\n    Now.\n    \"\"\"", "Says so.\n\nNow."},
        {"r\"\"\"Says so.\"\"\"", "Says so."},
        {"'Says so.'", "'Says so.'"},
        {"\"Says so.\"", "Says so."},
        {"", ""},
        {"//", ""},
        {"/**/", ""},
    };
    for (const auto& [raw, said] : cases) {
        EXPECT_EQ(extract::doc_text(raw, "csharp"), said) << raw;
    }
    // In every other language, these are words and comparisons, not XML.
    EXPECT_EQ(extract::doc_text("/// Usage: set <value>", "python"), "Usage: set <value>");
    EXPECT_EQ(extract::doc_text("/// rm <item> and a < b", "rust"), "rm <item> and a < b");
}

} // namespace
