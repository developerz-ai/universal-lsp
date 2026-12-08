#include "engine/update/verify.hpp"
#include "release_builder.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

namespace {

using ulsp::core::ErrorCode;
using ulsp::update::check_sum;
using ulsp::update::parse_minisign_key;
using ulsp::update::parse_sums;
using ulsp::update::sha256_hex;
using ulsp::update::verify_minisign;

std::string fixture(const std::string& name) {
    std::ifstream in(std::string(ULSP_UPDATE_FIXTURES) + "/" + name, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

TEST(EngineUpdateVerify, Sha256MatchesKnownVectors) {
    EXPECT_EQ(sha256_hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(sha256_hex("abc"),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(EngineUpdateVerify, ParsesSha256sumOutputInBothModes) {
    const std::string a(64, 'a');
    const std::string b(64, 'b');
    const auto sums = parse_sums(a + "  ulsp-linux-x64.tar.gz\n" + b + " *SHA256SUMS.x\r\n\n");
    ASSERT_TRUE(sums);
    EXPECT_EQ(sums.value().at("ulsp-linux-x64.tar.gz"), a);
    EXPECT_EQ(sums.value().at("SHA256SUMS.x"), b);
}

TEST(EngineUpdateVerify, RefusesMalformedOrDuplicatedSums) {
    const std::string a(64, 'a');
    EXPECT_FALSE(parse_sums("abc  file\n"));
    EXPECT_FALSE(parse_sums(std::string(64, 'A') + "  upper-case\n"));
    EXPECT_FALSE(parse_sums(a + " one-space\n"));
    const auto twice = parse_sums(a + "  x\n" + a + "  x\n");
    ASSERT_FALSE(twice);
    EXPECT_EQ(twice.error().code(), ErrorCode::integrity);
}

TEST(EngineUpdateVerify, CheckSumRefusesMismatchAndAbsence) {
    const auto sums = parse_sums(sha256_hex("good") + "  file\n");
    ASSERT_TRUE(sums);
    EXPECT_TRUE(check_sum(sums.value(), "file", "good"));
    const auto bad = check_sum(sums.value(), "file", "evil");
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), ErrorCode::integrity);
    EXPECT_FALSE(check_sum(sums.value(), "other", "good"));
}

// Interop: signatures made by the real `minisign` 0.12 tool (tests/engine/update/fixtures).
TEST(EngineUpdateVerify, VerifiesARealMinisignSignature) {
    const auto key = parse_minisign_key(fixture("test.pub"));
    ASSERT_TRUE(key);
    const auto comment = verify_minisign(key.value(), fixture("msg.minisig"), fixture("msg"));
    ASSERT_TRUE(comment) << comment.error().what();
    EXPECT_EQ(comment.value(), "trusted test comment");
}

TEST(EngineUpdateVerify, RefusesATamperedMessage) {
    const auto key = parse_minisign_key(fixture("test.pub"));
    ASSERT_TRUE(key);
    const auto result = verify_minisign(key.value(), fixture("msg.minisig"), "hello sums!\n");
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code(), ErrorCode::integrity);
}

TEST(EngineUpdateVerify, RefusesATamperedTrustedComment) {
    const auto key = parse_minisign_key(fixture("test.pub"));
    ASSERT_TRUE(key);
    std::string sig = fixture("msg.minisig");
    sig.replace(sig.find("trusted test comment"), 7, "TRUSTED");
    EXPECT_FALSE(verify_minisign(key.value(), sig, fixture("msg")));
}

TEST(EngineUpdateVerify, RefusesLegacyUnhashedSignatures) {
    const auto key = parse_minisign_key(fixture("test.pub"));
    ASSERT_TRUE(key);
    const auto result = verify_minisign(key.value(), fixture("msg.legacy.minisig"), fixture("msg"));
    ASSERT_FALSE(result);
    EXPECT_NE(std::string(result.error().what()).find("legacy"), std::string::npos);
}

TEST(EngineUpdateVerify, RefusesASignatureFromAnotherKey) {
    const ulsp::test::TestSigner other;
    const auto result = verify_minisign(other.key(), fixture("msg.minisig"), fixture("msg"));
    ASSERT_FALSE(result);
    EXPECT_NE(std::string(result.error().what()).find("this binary trusts key"), std::string::npos);
}

TEST(EngineUpdateVerify, TestSignerProducesWhatTheVerifierAccepts) {
    const ulsp::test::TestSigner signer;
    const auto key = parse_minisign_key(signer.public_file());
    ASSERT_TRUE(key);
    EXPECT_TRUE(verify_minisign(key.value(), signer.sign("sums", "c"), "sums"));
    EXPECT_FALSE(verify_minisign(key.value(), signer.sign("sums", "c"), "sumz"));
}

TEST(EngineUpdateVerify, RefusesMalformedKeysAndSignatures) {
    EXPECT_FALSE(parse_minisign_key("untrusted comment: x\nnot base64!\n"));
    EXPECT_FALSE(parse_minisign_key("QUJD\n"));
    const ulsp::test::TestSigner signer;
    EXPECT_FALSE(verify_minisign(signer.key(), "one line only", "x"));
    EXPECT_FALSE(verify_minisign(signer.key(), "", "x"));
}

TEST(EngineUpdateVerify, TheEmbeddedReleaseKeyParses) {
    const auto& key = ulsp::update::release_key();
    EXPECT_NE(key.public_key, (std::array<std::uint8_t, 32>{}));
}

} // namespace
