// Documentation written in XML (C#'s `/// <summary>`, C++ under MSVC): what it says, without
// the tags. It is known by its first element, never by the language of the file.
#include "analysis/extract/doc_text.hpp"

#include <gtest/gtest.h>

#include <string_view>
#include <utility>
#include <vector>

namespace {

using ulsp::analysis::extract::doc_text;
using Cases = std::vector<std::pair<std::string_view, std::string_view>>;

void expect_said(const Cases& cases) {
    for (const auto& [raw, said] : cases) {
        EXPECT_EQ(doc_text(raw), said) << raw;
    }
}

TEST(XmlDoc, SaysItsTextAndTheNamesItsAttributesGive) {
    expect_said({
        {"/// <summary>Opens the <see cref=\"Store\"/> file.</summary>\n"
         "/// <param name=\"path\">where</param>",
         "Opens the Store file.\n\npath: where"},
        {"///<summary>A lid.</summary>", "A lid."},
        {"/// <summary>\n/// Opens it.\n/// At once.\n/// </summary>\n"
         "/// <returns>\n/// The lid.\n/// </returns>",
         "Opens it.\nAt once.\n\nThe lid."},
        {"/** <summary>A lid.</summary> */", "A lid."},
        {"/// <exception cref=\"T:System.IO.IOException\">when shut</exception>",
         "System.IO.IOException: when shut"},
        {"/// <summary>Is <see langword=\"null\"/> or <paramref name='x'/>.</summary>",
         "Is null or x."},
        {"/// <summary>See <see cref=\"M:A.B(System.Int32)\">the other</see>.</summary>",
         "See the other."},
        {"/// <inheritdoc/>", ""},
        {"/// <inheritdoc cref=\"Base.Open\"/>", "Base.Open"},
    });
}

TEST(XmlDoc, KeepsNoValueThatIsMarkup) {
    expect_said({
        {"/// <summary>One of:\n/// <list type=\"bullet\">\n/// <item><description>a"
         "</description></item>\n/// <item><description>b</description></item>\n"
         "/// </list></summary>",
         "One of:\n\na\nb"},
        {"/// <include file='docs.xml' path='a/b'/>\n/// <summary>A lid.</summary>", "A lid."},
        {"/// <summary>Up.<br/>Down.<para>Then.</para></summary>", "Up.\nDown.\nThen."},
        {"/// <summary>Or nothing (<c>null</c>).</summary>", "Or nothing (null)."},
    });
}

TEST(XmlDoc, ReadsATagThatGoesOverLines) {
    expect_said({{"/// <summary>Like <see\n///   cref=\"Store\" />.</summary>", "Like Store."}});
}

TEST(XmlDoc, UndoesWhatXmlEscapes) {
    expect_said({
        {"/// <summary>A List&lt;T&gt; &amp; &quot;more&quot;, &amp;lt; stays.</summary>",
         "A List<T> & \"more\", &lt; stays."},
        {"/// <summary><![CDATA[a < b && <c>]]></summary>", "a < b && <c>"},
        {"/// <summary>AT&T &nope;</summary>", "AT&T &nope;"},
    });
}

TEST(XmlDoc, KeepsAnAngleBracketThatOpensNoTag) {
    expect_said({
        {"/// <summary>Vec<T> where a < b and i<3.</summary>", "Vec<T> where a < b and i<3."},
        {"/// <summary>Not closed, a <", "Not closed, a <"},
        {"/// <summary>Cut <see cref=\"Sto", "Cut <see cref=\"Sto"},
    });
}

TEST(XmlDoc, IsKnownByAnElementInASentenceToo) {
    expect_said({
        {"/// Skips <see langword=\"null\"/> (or nothing).", "Skips null (or nothing)."},
        {"/// <code language=\"csharp\">x</code>\n/// Returns a <see cref=\"Foo\"/>.",
         "x\nReturns a Foo."},
        {"/// <param name=\"path\"><see langword=\"null\"/> to skip.</param>",
         "path: null to skip."},
        {"/// see <see> and <see for=\"x>", "see <see> and <see for=\"x>"},
    });
}

// A placeholder in the usage line of a script, HTML in Javadoc, Rust's generics, a
// TypeScript directive: none of them begins as an XML documentation does.
TEST(XmlDoc, IsNoCommentThatOnlyHasAngleBrackets) {
    expect_said({
        {"# usage: set <value> <code>", "usage: set <value> <code>"},
        {"# <value> is what to set", "<value> is what to set"},
        {"# <param> the name", "<param> the name"},
        {"/// Uses <c>Vec<T></c>.", "Uses <c>Vec<T></c>."},
        {"/** <p>Opens it.</p> */", "<p>Opens it.</p>"},
        {"/// <T> is what it holds", "<T> is what it holds"},
        {"/// <reference path=\"a.d.ts\" />", "<reference path=\"a.d.ts\" />"},
        {"/// <summaryOf> it", "<summaryOf> it"},
    });
}

} // namespace
