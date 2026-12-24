# Read by hand: where SCIP is silent

`bin/qa scip fmt` counts a certain edge wrong in `raw` and `adjusted` when SCIP does not
confirm it, also where SCIP says nothing at all. For C++ that is most of what is counted
wrong, so the C++ row is held to the edges SCIP has an opinion on
([qa.md](qa.md#ground-truth-binqa-scip)), and what it is silent on is not judged. Not judged
is not right: these samples say what is in there.

A and B were read on 2026-12-23, on `fmt` at the pinned revision with the engine at `ccc55797`:
857 silent edges, 562 of them with every use in the text of a `#define` (561 in the vendored
googletest under `test/gtest`, one in fmt itself) and 295 elsewhere, 238 of those in
templates.

| Sample      | Seed     | Drawn from            | Read | Right | Wrong | Cannot be told |
| ----------- | -------- | --------------------- | ---- | ----- | ----- | -------------- |
| A           | 20261223 | the 562 in macro text | 60   | 60    | 0     | 0              |
| B, 1 to 40  | 7742     | the 562 in macro text | 40   | 40    | 0     | 0              |
| B, 41 to 80 | 7743     | the 295 elsewhere     | 40   | 38    | 1     | 1              |
| C           | 20261224 | the 192 new ones      | 80   | 79    | 0     | 1              |

A was read by the author of the C and C++ rules, B (seed 7741, one more for each half) by
another reader, who wrote the verdicts down before opening A's and then agreed with all 60.
Four edges are in both samples, so the 140 lines of A and B are 136 edges.

- **Wrong**, B 53: `MOCK_METHOD(std::streamsize, xsputn, (const void*, std::streamsize))`
  declares an overload of its own; the edge goes to the one written out on the next line
  ([known-limits.md](../analysis/known-limits.md)).
- **Cannot be told**, B 54: `GTEST_LOCK_EXCLUDED_(mutex_)` expands to nothing, so whether
  `mutex_` is used there depends on what one calls a use.

C was read on 2026-12-24 with the engine at `2ea1bb48`, by the author of that change alone. It
finds 1,018 silent edges, 593 in macro text. C is drawn from the 192, 37 of them in macro text,
that the graph of `c3525a72` does not have: what was added is what had to be shown right.

- **Cannot be told**, C 24: `fmt::is_char<char>()` goes to the template, and the next line of
  `base.h` has the full specialisation for `char`, which is the one the compiler takes.

## Drawing one

Run the row, then draw from its report. The order is a hash of seed and edge, so the same seed
draws the same edges again, less those that are gone:

```bash
bin/qa scip fmt
bun scripts/qa/scip-sample.ts tmp/qa/<date>/scip-fmt.json 20261223 60 --macro-text
```

That draws A. B came from a script of its reader's (mulberry32 and a Fisher-Yates shuffle over
the edges in the order of the export), which is not kept: its edges are below, to be read
again. An edge is right when the name, where the source writes it, means the definition it goes
to; the only definition of its name is not right for that alone.

When the share of silent edges grows past its pin, draw from the new ones with a new seed, read
them, and add the sample here before raising the pin.

## Sample A

All right.

```text
1. test/gtest/gmock-gtest-all.cc:215 EXPECT_FATAL_FAILURE -reads-> class testing::ScopedFakeTestPartResultReporter test/gtest/gmock-gtest-all.cc:126
2. test/gtest/gtest/gtest.h:11970 GTEST_ASSERT_GT -calls-> macro ASSERT_PRED_FORMAT2 test/gtest/gtest/gtest.h:10099
3. test/gtest/gtest/gtest.h:7570 GTEST_UNSUPPORTED_DEATH_TEST -calls-> macro GTEST_SUPPRESS_UNREACHABLE_CODE_WARNING_BELOW_ test/gtest/gtest/gtest.h:4740
4. test/gtest/gmock/gmock.h:10411 GMOCK_INTERNAL_ASSERT_VALID_SPEC_ELEMENT -calls-> macro GMOCK_INTERNAL_DETECT_OVERRIDE test/gtest/gmock/gmock.h:10428
5. test/gtest/gmock-gtest-all.cc:295 EXPECT_NONFATAL_FAILURE_ON_ALL_THREADS -reads-> class testing::TestPartResultArray test/gtest/gtest/gtest.h:7953
6. test/gtest/gtest/gtest.h:9587 REGISTER_TYPED_TEST_CASE_P -calls-> function testing::internal::RegisterTypedTestCase_P_IsDeprecated test/gtest/gtest/gtest.h:4690
7. test/gtest/gmock-gtest-all.cc:232 EXPECT_FATAL_FAILURE_ON_ALL_THREADS -reads-> enum_member testing::ScopedFakeTestPartResultReporter::InterceptMode::INTERCEPT_ALL_THREADS test/gtest/gmock-gtest-all.cc:132
8. test/gtest/gmock/gmock.h:2486 GMOCK_ACTION_TYPE_GVALUE_PARAMS_ -calls-> macro GMOCK_PP_TAIL test/gtest/gmock/gmock.h:828
9. test/gtest/gmock/gmock.h:10572 MOCK_METHOD10_T -calls-> macro MOCK_METHOD10 test/gtest/gmock/gmock.h:10536
10. test/gtest/gtest/gtest.h:12052 EXPECT_DOUBLE_EQ -reads-> function testing::internal::CmpHelperFloatingPointEQ test/gtest/gtest/gtest.h:11637
11. test/gtest/gmock-gtest-all.cc:281 EXPECT_NONFATAL_FAILURE -reads-> class testing::internal::SingleFailureChecker test/gtest/gmock-gtest-all.cc:172
12. test/gtest/gtest/gtest.h:11836 GTEST_SUCCEED -calls-> macro GTEST_SUCCESS_ test/gtest/gtest/gtest.h:4729
13. test/gtest/gtest/gtest.h:12060 ASSERT_DOUBLE_EQ -reads-> function testing::internal::CmpHelperFloatingPointEQ test/gtest/gtest/gtest.h:11637
14. test/gtest/gtest/gtest.h:12288 TEST_F -reads-> function testing::internal::GetTypeId test/gtest/gtest/gtest.h:3813
15. test/gtest/gtest/gtest.h:4886 GTEST_TEST_NO_FATAL_FAILURE_ -calls-> macro GTEST_CONCAT_TOKEN_ test/gtest/gtest/gtest.h:3456
16. test/gtest/gtest/gtest.h:11817 ADD_FAILURE_AT -calls-> macro GTEST_MESSAGE_AT_ test/gtest/gtest/gtest.h:4716
17. test/gtest/gtest/gtest.h:10139 GTEST_PRED3_ -calls-> function testing::AssertPred3Helper test/gtest/gtest/gtest.h:10112
18. test/gtest/gtest/gtest.h:9180 INSTANTIATE_TEST_SUITE_P -calls-> macro GTEST_GET_FIRST_ test/gtest/gtest/gtest.h:9177
19. test/gtest/gtest/gtest.h:9612 INSTANTIATE_TYPED_TEST_CASE_P -reads-> macro INSTANTIATE_TYPED_TEST_SUITE_P test/gtest/gtest/gtest.h:9593
20. test/gtest/gtest/gtest.h:10099 ASSERT_PRED_FORMAT2 -reads-> macro GTEST_FATAL_FAILURE_ test/gtest/gtest/gtest.h:4723
21. test/gtest/gmock/gmock.h:10570 MOCK_METHOD8_T -calls-> macro MOCK_METHOD8 test/gtest/gmock/gmock.h:10534
22. test/gtest/gmock/gmock.h:10450 GMOCK_INTERNAL_GET_CALLTYPE_IMPL -reads-> macro GMOCK_INTERNAL_GET_VALUE_CALLTYPE test/gtest/gmock/gmock.h:10463
23. test/gtest/gtest/gtest.h:7589 EXPECT_DEATH_IF_SUPPORTED -calls-> macro EXPECT_DEATH test/gtest/gtest/gtest.h:7444
24. test/gtest/gmock/gmock.h:365 GMOCK_DEFINE_int32_ -calls-> macro GMOCK_FLAG test/gtest/gmock/gmock.h:352
25. test/gtest/gmock/gmock.h:10568 MOCK_METHOD6_T -calls-> macro MOCK_METHOD6 test/gtest/gmock/gmock.h:10532
26. test/gtest/gmock/gmock.h:1054 GMOCK_PP_INTERNAL_FOR_EACH_IMPL_14 -calls-> macro GMOCK_PP_INTERNAL_CALL_MACRO test/gtest/gmock/gmock.h:1001
27. test/gtest/gtest/gtest.h:11960 GTEST_ASSERT_EQ -reads-> class testing::internal::EqHelper test/gtest/gtest/gtest.h:11456
28. test/gtest/gmock-gtest-all.cc:281 EXPECT_NONFATAL_FAILURE -reads-> class testing::ScopedFakeTestPartResultReporter test/gtest/gmock-gtest-all.cc:126
29. test/gtest/gmock/gmock.h:10484 GMOCK_INTERNAL_SIGNATURE -reads-> macro GMOCK_PP_REMOVE_PARENS test/gtest/gmock/gmock.h:909
30. test/gtest/gtest/gtest.h:11861 ASSERT_NO_THROW -reads-> macro GTEST_FATAL_FAILURE_ test/gtest/gtest/gtest.h:4723
31. test/gtest/gmock/gmock.h:8218 GMOCK_INTERNAL_MATCHER_TYPE_PARAMS -reads-> macro GMOCK_INTERNAL_MATCHER_TYPE_PARAM test/gtest/gmock/gmock.h:8220
32. test/gtest/gmock/gmock.h:10551 MOCK_CONST_METHOD6 -calls-> macro GMOCK_INTERNAL_MOCK_METHODN test/gtest/gmock/gmock.h:10678
33. test/gtest/gmock/gmock.h:1058 GMOCK_PP_INTERNAL_FOR_EACH_IMPL_15 -reads-> macro GMOCK_PP_TAIL test/gtest/gmock/gmock.h:828
34. test/gtest/gmock/gmock.h:10458 GMOCK_INTERNAL_IS_CALLTYPE -calls-> macro GMOCK_PP_CAT test/gtest/gmock/gmock.h:789
35. test/gtest/gtest/gtest.h:10284 ASSERT_PRED5 -reads-> macro GTEST_FATAL_FAILURE_ test/gtest/gtest/gtest.h:4723
36. test/gtest/gtest/gtest.h:4839 GTEST_TEST_NO_THROW_ -calls-> macro GTEST_SUPPRESS_UNREACHABLE_CODE_WARNING_BELOW_ test/gtest/gtest/gtest.h:4740
37. test/gtest/gmock/gmock.h:2500 GMOCK_ACTION_FIELD_PARAMS_ -calls-> macro GMOCK_PP_FOR_EACH test/gtest/gmock/gmock.h:915
38. test/gtest/gtest/gtest.h:4886 GTEST_TEST_NO_FATAL_FAILURE_ -reads-> class testing::internal::HasNewFatalFailureHelper test/gtest/gtest/gtest.h:7988
39. test/gtest/gmock/gmock.h:10678 GMOCK_INTERNAL_MOCK_METHODN -calls-> macro GMOCK_INTERNAL_ASSERT_VALID_SIGNATURE test/gtest/gmock/gmock.h:10333
40. test/gtest/gmock/gmock.h:1046 GMOCK_PP_INTERNAL_FOR_EACH_IMPL_12 -reads-> macro GMOCK_PP_HEAD test/gtest/gmock/gmock.h:824
41. test/gtest/gmock/gmock.h:8234 GMOCK_INTERNAL_MATCHER_MEMBERS -calls-> macro GMOCK_PP_FOR_EACH test/gtest/gmock/gmock.h:915
42. test/gtest/gmock/gmock.h:2473 GMOCK_ACTION_TEMPLATE_ARGS_NAMES_ -calls-> macro GMOCK_PP_TAIL test/gtest/gmock/gmock.h:828
43. test/gtest/gmock/gmock.h:8162 GMOCK_INTERNAL_MATCHER -reads-> class testing::MatcherInterface test/gtest/gtest/gtest.h:6233
44. test/gtest/gtest/gtest.h:9133 TEST_P -reads-> class testing::internal::TestMetaFactory test/gtest/gtest/gtest.h:8387
45. test/gtest/gtest/gtest.h:10211 EXPECT_PRED_FORMAT4 -reads-> macro GTEST_NONFATAL_FAILURE_ test/gtest/gtest/gtest.h:4726
46. test/gtest/gmock/gmock.h:2543 ACTION -reads-> macro GMOCK_ACTION_TEMPLATE_ARGS_NAMES_ test/gtest/gmock/gmock.h:2473
47. test/gtest/gmock/gmock.h:10596 MOCK_METHOD5_WITH_CALLTYPE -calls-> macro GMOCK_INTERNAL_MOCK_METHODN test/gtest/gmock/gmock.h:10678
48. test/gtest/gtest/gtest-spi.h:210 EXPECT_NONFATAL_FAILURE -reads-> class testing::ScopedFakeTestPartResultReporter test/gtest/gtest/gtest-spi.h:55
49. test/gtest/gtest/gtest.h:10099 ASSERT_PRED_FORMAT2 -calls-> macro GTEST_PRED_FORMAT2_ test/gtest/gtest/gtest.h:10080
50. test/gtest/gmock/gmock.h:10458 GMOCK_INTERNAL_IS_CALLTYPE -calls-> macro GMOCK_INTERNAL_IS_CALLTYPE_I test/gtest/gmock/gmock.h:10461
51. test/gtest/gmock/gmock.h:2503 GMOCK_INTERNAL_ACTION -reads-> macro GMOCK_ACTION_ARG_TYPES_AND_NAMES_UNUSED_ test/gtest/gmock/gmock.h:2464
52. test/gtest/gmock-gtest-all.cc:215 EXPECT_FATAL_FAILURE -calls-> function testing::internal::AlwaysFalse test/gtest/gtest/gtest.h:4222
53. test/gtest/gmock/gmock.h:2503 GMOCK_INTERNAL_ACTION -calls-> macro GMOCK_ACTION_TYPE_PARAMS_ test/gtest/gmock/gmock.h:2481
54. test/gtest/gmock/gmock.h:10411 GMOCK_INTERNAL_ASSERT_VALID_SPEC_ELEMENT -calls-> macro GMOCK_INTERNAL_DETECT_FINAL test/gtest/gmock/gmock.h:10433
55. test/gtest/gmock/gmock.h:10411 GMOCK_INTERNAL_ASSERT_VALID_SPEC_ELEMENT -calls-> macro GMOCK_INTERNAL_DETECT_REF test/gtest/gmock/gmock.h:10443
56. test/gtest/gmock/gmock.h:10623 MOCK_CONST_METHOD7_WITH_CALLTYPE -calls-> macro GMOCK_INTERNAL_MOCK_METHODN test/gtest/gmock/gmock.h:10678
57. test/gtest/gmock/gmock.h:2481 GMOCK_ACTION_TYPE_PARAMS_ -calls-> macro GMOCK_PP_TAIL test/gtest/gmock/gmock.h:828
58. test/gtest/gmock/gmock.h:10629 MOCK_CONST_METHOD10_WITH_CALLTYPE -calls-> macro GMOCK_INTERNAL_MOCK_METHODN test/gtest/gmock/gmock.h:10678
59. test/gtest/gmock/gmock.h:2491 GMOCK_ACTION_GVALUE_PARAMS_ -reads-> macro GMOCK_INTERNAL_GVALUE_PARAM test/gtest/gmock/gmock.h:2489
60. test/gtest/gmock/gmock.h:10531 MOCK_METHOD5 -calls-> macro GMOCK_INTERNAL_MOCK_METHODN test/gtest/gmock/gmock.h:10678
```

## Sample B

All right but 53 (wrong) and 54 (cannot be told).

```text
1. test/gtest/gmock/gmock.h:10636 MOCK_METHOD2_T_WITH_CALLTYPE -calls-> macro MOCK_METHOD2_WITH_CALLTYPE test/gtest/gmock/gmock.h:10590
2. test/gtest/gmock/gmock.h:1046 GMOCK_PP_INTERNAL_FOR_EACH_IMPL_12 -reads-> macro GMOCK_PP_HEAD test/gtest/gmock/gmock.h:824
3. test/gtest/gmock/gmock.h:1022 GMOCK_PP_INTERNAL_FOR_EACH_IMPL_6 -calls-> macro GMOCK_PP_INC test/gtest/gmock/gmock.h:928
4. test/gtest/gmock/gmock.h:1014 GMOCK_PP_INTERNAL_FOR_EACH_IMPL_4 -calls-> macro GMOCK_PP_INTERNAL_FOR_EACH_IMPL_3 test/gtest/gmock/gmock.h:1010
5. test/gtest/gtest/gtest.h:11960 GTEST_ASSERT_EQ -calls-> macro ASSERT_PRED_FORMAT2 test/gtest/gtest/gtest.h:10099
6. test/gtest/gmock/gmock.h:2567 ACTION_P -calls-> macro GMOCK_INTERNAL_ACTION test/gtest/gmock/gmock.h:2503
7. test/gtest/gtest/gtest.h:11970 GTEST_ASSERT_GT -calls-> macro ASSERT_PRED_FORMAT2 test/gtest/gtest/gtest.h:10099
8. test/gtest/gtest/gtest.h:10156 ASSERT_PRED3 -reads-> macro GTEST_FATAL_FAILURE_ test/gtest/gtest/gtest.h:4723
9. test/gtest/gmock/gmock.h:1022 GMOCK_PP_INTERNAL_FOR_EACH_IMPL_6 -calls-> macro GMOCK_PP_INTERNAL_CALL_MACRO test/gtest/gmock/gmock.h:1001
10. test/gtest/gtest/gtest.h:9552 TYPED_TEST_CASE_P -calls-> function testing::internal::TypedTestCase_P_IsDeprecated test/gtest/gtest/gtest.h:4680
11. test/gtest/gmock/gmock.h:10411 GMOCK_INTERNAL_ASSERT_VALID_SPEC_ELEMENT -calls-> macro GMOCK_INTERNAL_DETECT_REF test/gtest/gmock/gmock.h:10443
12. test/gtest/gtest/gtest.h:11863 ASSERT_ANY_THROW -calls-> macro GTEST_TEST_ANY_THROW_ test/gtest/gtest/gtest.h:4855
13. test/gtest/gmock/gmock.h:10463 GMOCK_INTERNAL_GET_VALUE_CALLTYPE -calls-> macro GMOCK_INTERNAL_GET_VALUE_CALLTYPE_I test/gtest/gmock/gmock.h:10466
14. test/gtest/gtest/gtest.h:9515 TYPED_TEST_CASE -reads-> macro TYPED_TEST_SUITE test/gtest/gtest/gtest.h:9478
15. test/gtest/gtest/gtest-spi.h:210 EXPECT_NONFATAL_FAILURE -reads-> class testing::TestPartResultArray test/gtest/gtest/gtest.h:7953
16. test/gtest/gmock/gmock.h:2464 GMOCK_ACTION_ARG_TYPES_AND_NAMES_UNUSED_ -reads-> macro GMOCK_INTERNAL_ARG_UNUSED test/gtest/gmock/gmock.h:2462
17. test/gtest/gmock/gmock.h:1050 GMOCK_PP_INTERNAL_FOR_EACH_IMPL_13 -calls-> macro GMOCK_PP_INC test/gtest/gmock/gmock.h:928
18. test/gtest/gmock/gmock.h:10598 MOCK_METHOD6_WITH_CALLTYPE -calls-> macro GMOCK_INTERNAL_MOCK_METHODN test/gtest/gmock/gmock.h:10678
19. test/gtest/gmock/gmock.h:10638 MOCK_METHOD3_T_WITH_CALLTYPE -calls-> macro MOCK_METHOD3_WITH_CALLTYPE test/gtest/gmock/gmock.h:10592
20. test/gtest/gtest/gtest.h:1292 GTEST_REFERENCE_TO_CONST_ -reads-> struct testing::internal::ConstRef test/gtest/gtest/gtest.h:1287
21. test/gtest/gtest/gtest-spi.h:224 EXPECT_NONFATAL_FAILURE_ON_ALL_THREADS -reads-> enum_member testing::TestPartResult::Type::kNonFatalFailure test/gtest/gtest/gtest.h:7879
22. test/gtest/gmock/gmock.h:10625 MOCK_CONST_METHOD8_WITH_CALLTYPE -calls-> macro GMOCK_INTERNAL_MOCK_METHODN test/gtest/gmock/gmock.h:10678
23. test/gtest/gmock/gmock.h:1022 GMOCK_PP_INTERNAL_FOR_EACH_IMPL_6 -reads-> macro GMOCK_PP_TAIL test/gtest/gmock/gmock.h:828
24. test/gtest/gtest/gtest.h:12020 EXPECT_STRCASEEQ -calls-> macro EXPECT_PRED_FORMAT2 test/gtest/gtest/gtest.h:10095
25. test/gtest/gmock/gmock.h:10344 GMOCK_INTERNAL_ASSERT_VALID_SPEC -reads-> macro GMOCK_INTERNAL_ASSERT_VALID_SPEC_ELEMENT test/gtest/gmock/gmock.h:10411
26. test/gtest/gmock/gmock.h:10484 GMOCK_INTERNAL_SIGNATURE -reads-> macro GMOCK_PP_REMOVE_PARENS test/gtest/gmock/gmock.h:909
27. test/gtest/gtest/gtest.h:9484 TYPED_TEST -calls-> struct testing::internal::CodeLocation test/gtest/gtest/gtest.h:3870
28. test/gtest/gmock/gmock.h:1054 GMOCK_PP_INTERNAL_FOR_EACH_IMPL_14 -calls-> macro GMOCK_PP_INTERNAL_FOR_EACH_IMPL_13 test/gtest/gmock/gmock.h:1050
29. test/gtest/gmock/gmock.h:1042 GMOCK_PP_INTERNAL_FOR_EACH_IMPL_11 -calls-> macro GMOCK_PP_INC test/gtest/gmock/gmock.h:928
30. test/gtest/gtest/gtest.h:4716 GTEST_MESSAGE_AT_ -calls-> class testing::Message test/gtest/gtest/gtest.h:2752
31. test/gtest/gmock/gmock.h:2486 GMOCK_ACTION_TYPE_GVALUE_PARAMS_ -calls-> macro GMOCK_PP_FOR_EACH test/gtest/gmock/gmock.h:915
32. test/gtest/gtest/gtest.h:9593 INSTANTIATE_TYPED_TEST_SUITE_P -calls-> macro GTEST_TYPED_TEST_SUITE_P_STATE_ test/gtest/gtest/gtest.h:9533
33. test/gtest/gmock/gmock.h:1058 GMOCK_PP_INTERNAL_FOR_EACH_IMPL_15 -calls-> macro GMOCK_PP_INTERNAL_CALL_MACRO test/gtest/gmock/gmock.h:1001
34. test/gtest/gtest/gtest-spi.h:144 EXPECT_FATAL_FAILURE -reads-> enum_member testing::TestPartResult::Type::kFatalFailure test/gtest/gtest/gtest.h:7880
35. test/gtest/gmock/gmock.h:8155 MATCHER_P9 -calls-> macro GMOCK_INTERNAL_MATCHER test/gtest/gmock/gmock.h:8162
36. test/gtest/gmock/gmock.h:8162 GMOCK_INTERNAL_MATCHER -reads-> class testing::MatchResultListener test/gtest/gtest/gtest.h:6171
37. test/gtest/gmock-gtest-all.cc:8538 GTEST_DEATH_TEST_CHECK_ -calls-> function testing::internal::StreamableToString test/gtest/gtest/gtest.h:2871
38. test/gtest/gmock/gmock.h:10347 GMOCK_INTERNAL_MOCK_METHOD_IMPL -reads-> class testing::internal::WithoutMatchers test/gtest/gmock/gmock.h:599
39. test/gtest/gtest/gtest.h:10280 EXPECT_PRED5 -calls-> macro GTEST_PRED5_ test/gtest/gtest/gtest.h:10263
40. test/gtest/gmock/gmock.h:10314 GMOCK_INTERNAL_MOCK_METHOD_ARG_6 -calls-> macro GMOCK_INTERNAL_WRONG_ARITY test/gtest/gmock/gmock.h:10320
41. include/fmt/base.h:2744 formattable -references-> type remove_reference_t include/fmt/base.h:316
42. include/fmt/color.h:559 formatter<detail::styled_arg<T>, Char>::format -calls-> method text_style::get_foreground include/fmt/color.h:274
43. test/gtest/gmock/gmock.h:9622 testing::internal::ActionResultHolder::PerformAction -instantiates-> class testing::internal::ActionResultHolder test/gtest/gmock/gmock.h:9594
44. include/fmt/format.h:789 basic_memory_buffer::grow -calls-> method detail::buffer::set include/fmt/base.h:1735
45. src/format.cc:39 detail::thousands_sep_impl -references-> struct detail::locale_ref include/fmt/base.h:2266
46. include/fmt/base.h:2318 detail::named_arg_store::named_arg_store -references-> struct detail::named_arg_store include/fmt/base.h:2305
47. include/fmt/ranges.h:375 range_formatter< T, Char, enable_if_t<conjunction<std::is_same<T, remove_cvref_t<T>>, is_formattable<T, Char>>::value>> -references-> type is_formattable include/fmt/base.h:2739
48. test/gtest/gmock/gmock.h:11620 testing::StrictMock::GTEST_DISALLOW_COPY_AND_ASSIGN_ -references-> class testing::StrictMock test/gtest/gmock/gmock.h:11583
49. test/scan.h:646 scan -calls-> method scan_data::make_args test/scan.h:593
50. include/fmt/ranges.h:767 formatter< T, Char, enable_if_t<conjunction<detail::is_container_adaptor_like<T>, bool_constant<range_format_kind<T, Char>::value == range_format::disabled>>::value>> -reads-> enum_member range_format::disabled include/fmt/ranges.h:25
51. include/fmt/format.h:3900 formatter<group_digits_view<T>>::format -reads-> field detail::write_int_arg::prefix include/fmt/format.h:1951
52. include/fmt/base.h:2739 is_formattable -references-> type detail::mapped_t include/fmt/base.h:1189
53. test/ostream-test.cc:143 TEST::mock_streambuf::MOCK_METHOD -references-> method TEST::mock_streambuf::xsputn test/ostream-test.cc:144
54. test/gtest/gtest/gtest.h:11359 testing::UnitTest::GTEST_LOCK_EXCLUDED_ -references-> field testing::UnitTest::mutex_ test/gtest/gtest/gtest.h:11367
55. test/base-test.cc:741 TEST -references-> struct implicitly_convertible_to_string_view test/base-test.cc:737
56. include/fmt/format.h:3978 literals::char_t -reads-> field detail::fixed_string::data include/fmt/format.h:949
57. include/fmt/base.h:2326 detail::named_arg_store::named_arg_store -references-> struct detail::named_arg_store include/fmt/base.h:2305
58. test/gtest/gtest/gtest.h:8847 testing::internal::CartesianProductGenerator::IteratorImpl<IndexSequence<I...>>::AdvanceIfEnd -calls-> method testing::internal::CartesianProductGenerator::IteratorImpl<IndexSequence<I...>>::AdvanceIfEnd test/gtest/gtest/gtest.h:8847
59. include/fmt/format.h:3599 detail::format_handler::on_format_specs -calls-> method basic_format_arg::type include/fmt/base.h:2474
60. include/fmt/std.h:683 formatter<std::complex<T>, Char>::format -reads-> field detail::dynamic_format_specs::precision_ref include/fmt/base.h:1251
61. test/gtest/gtest/gtest.h:4555 testing::internal::MakeIndexSequenceImpl -references-> struct testing::internal::MakeIndexSequenceImpl test/gtest/gtest/gtest.h:4555
62. test/gtest/gtest/gtest.h:8363 testing::internal::ParameterizedTestFactory::GTEST_DISALLOW_COPY_AND_ASSIGN_ -references-> class testing::internal::ParameterizedTestFactory test/gtest/gtest/gtest.h:8350
63. include/fmt/base.h:2739 is_formattable -references-> type conditional_t include/fmt/base.h:313
64. test/xchar-test.cc:66 TEST -references-> struct explicitly_convertible_to_wstring_view test/xchar-test.cc:62
65. test/gtest/gtest/gtest.h:3432 testing::internal::GenerateTypeList::proxy -references-> struct testing::internal::is_proxy_type_list test/gtest/gtest/gtest.h:3421
66. test/gtest/gmock/gmock.h:3398 testing::SafeMatcherCast -reads-> type testing::SafeMatcherCast::RawT test/gtest/gmock/gmock.h:3409
67. test/gtest/gmock/gmock.h:4209 testing::internal::AllOfMatcher -references-> class testing::internal::AllOfMatcherImpl test/gtest/gmock/gmock.h:4111
68. include/fmt/std.h:683 formatter<std::complex<T>, Char>::format -reads-> field detail::dynamic_format_specs::width_ref include/fmt/base.h:1250
69. include/fmt/base.h:1103 detail::use_format_as< T, bool_constant<std::is_arithmetic<format_as_result<T>>::value>> -references-> type detail::format_as_result include/fmt/base.h:1089
70. test/gtest/gtest/gtest.h:8399 testing::internal::TestMetaFactory::GTEST_DISALLOW_COPY_AND_ASSIGN_ -references-> class testing::internal::TestMetaFactory test/gtest/gtest/gtest.h:8387
71. include/fmt/base.h:2207 detail::value::value -references-> type remove_reference_t include/fmt/base.h:316
72. test/gtest/gmock/gmock.h:4303 testing::internal::AnyOfArrayMatcher -references-> class testing::internal::AnyOfMatcherImpl test/gtest/gmock/gmock.h:4216
73. include/fmt/base.h:2868 vformat_to -reads-> field format_to_n_result::size include/fmt/base.h:2828
74. test/gtest/gmock/gmock.h:9611 testing::internal::ActionResultHolder::PerformDefaultAction -instantiates-> class testing::internal::ActionResultHolder test/gtest/gmock/gmock.h:9594
75. include/fmt/ranges.h:390 range_formatter< T, Char, enable_if_t<conjunction<std::is_same<T, remove_cvref_t<T>>, is_formattable<T, Char>>::value>>::write_debug_string -calls-> method detail::buffer::push_back include/fmt/base.h:1781
76. test/std-test.cc:221 TEST -references-> struct TEST::unformattable test/std-test.cc:234
77. test/gtest/gmock/gmock.h:3398 testing::SafeMatcherCast -reads-> type testing::SafeMatcherCast::RawU test/gtest/gmock/gmock.h:3410
78. test/gtest/gtest/gtest.h:8152 testing::internal::ParamGenerator::end -calls-> method testing::internal::ParamGeneratorInterface::End test/gtest/gtest/gtest.h:8130
79. include/fmt/ranges.h:491 formatter< R, Char, enable_if_t<conjunction< bool_constant< range_format_kind<R, Char>::value != range_format::disabled && range_format_kind<R, Char>::value != range_format::map && range_format_kind<R, Char>::value != range_format::string && range_format_kind<R, Char>::value != range_format::debug_string>, detail::is_formattable_delayed<R, Char>>::value>> -reads-> enum_member range_format::string include/fmt/ranges.h:25
80. include/fmt/xchar.h:38 detail::format_string_char< S, enable_if_t<std::is_base_of<detail::compile_string, S>::value>> -references-> struct detail::compile_string include/fmt/base.h:1639
```

## Sample C

All right but 24 (cannot be told).

```text
1. test/gtest/gtest/gtest-spi.h:144 EXPECT_FATAL_FAILURE -reads-> class testing::TestPartResult test/gtest/gtest/gtest.h:7873
2. test/chrono-test.cc:638 TEST -calls-> function runtime include/fmt/base.h:2675
3. include/fmt/format.h:4054 FMT_STRING_IMPL -reads-> class basic_string_view include/fmt/base.h:518
4. test/format-test.cc:855 TEST -calls-> function runtime include/fmt/base.h:2675
5. test/module-test.cc:155 TEST -calls-> function format_to_n include/fmt/base.h:2849
6. test/gtest/gtest/gtest-spi.h:210 EXPECT_NONFATAL_FAILURE -reads-> class testing::TestPartResult test/gtest/gtest/gtest.h:7873
7. test/module-test.cc:277 TEST -calls-> function make_format_args include/fmt/base.h:2769
8. test/scan.h:568 detail::make_args -references-> type detail::make_args::element_type test/scan.h:570
9. include/fmt/chrono.h:1882 detail::chrono_formatter::on_second -reads-> method detail::tm_writer::on_second include/fmt/chrono.h:1516
10. test/gtest/gmock-gtest-all.cc:232 EXPECT_FATAL_FAILURE_ON_ALL_THREADS -reads-> class testing::TestPartResult test/gtest/gtest/gtest.h:7873
11. test/format-test.cc:604 TEST -calls-> function runtime include/fmt/base.h:2675
12. include/fmt/format.h:3359 detail::write::floaty_uint -references-> type detail::write::floaty include/fmt/format.h:3358
13. include/fmt/format.h:4054 FMT_STRING_IMPL -reads-> type remove_cvref_t include/fmt/base.h:320
14. test/format-test.cc:823 TEST -calls-> function runtime include/fmt/base.h:2675
15. test/xchar-test.cc:88 TEST -references-> type is_formattable include/fmt/base.h:2739
16. test/format-test.cc:885 TEST -calls-> function runtime include/fmt/base.h:2675
17. src/format.cc:13 detail::dragonbox::to_decimal -references-> struct detail::dragonbox::decimal_fp include/fmt/format.h:1451
18. test/gtest/gtest/gtest.h:5369 testing::internal::PrintWithFallback::Printer -references-> struct testing::internal::PointerPrinter test/gtest/gtest/gtest.h:5241
19. src/format.cc:21 detail::locale_ref::get<std::locale> -references-> struct detail::locale_ref include/fmt/base.h:2266
20. test/module-test.cc:372 TEST -calls-> method format_int::data include/fmt/format.h:4041
21. test/module-test.cc:209 TEST -calls-> function make_format_args include/fmt/base.h:2769
22. test/format-test.cc:1209 check_unknown_types -calls-> function runtime include/fmt/base.h:2675
23. test/gtest/gtest/gtest.h:5369 testing::internal::PrintWithFallback::Printer -references-> struct testing::internal::FunctionPointerPrinter test/gtest/gtest/gtest.h:5226
24. test/module-test.cc:321 TEST -calls-> struct is_char include/fmt/base.h:629
25. test/chrono-test.cc:679 TEST -calls-> function runtime include/fmt/base.h:2675
26. test/module-test.cc:330 TEST -calls-> function ptr include/fmt/format.h:3807
27. test/gtest/gtest/gtest.h:4624 testing::internal::FlatTupleBase<FlatTuple<T...>, IndexSequence<Idx...>>::Get -references-> class testing::internal::FlatTuple test/gtest/gtest/gtest.h:4654
28. test/gtest/gtest/gtest-spi.h:161 EXPECT_FATAL_FAILURE_ON_ALL_THREADS -reads-> class testing::TestPartResult test/gtest/gtest/gtest.h:7873
29. test/base-test.cc:120 TEST -references-> class detail::buffer include/fmt/base.h:1712
30. test/format-test.cc:1721 TEST -calls-> function runtime include/fmt/base.h:2675
31. test/base-test.cc:741 TEST -references-> type is_formattable include/fmt/base.h:2739
32. test/ostream-test.cc:82 TEST -calls-> function runtime include/fmt/base.h:2675
33. test/format-test.cc:2043 TEST -references-> struct formatter include/fmt/base.h:665
34. test/module-test.cc:182 TEST -references-> class basic_format_args include/fmt/base.h:2523
35. test/base-test.cc:345 CHECK_ARG -reads-> class basic_format_arg include/fmt/base.h:2442
36. test/gtest/gtest/gtest.h:5189 testing::internal::ContainerPrinter -references-> struct testing::internal::IsRecursiveContainer test/gtest/gtest/gtest.h:4385
37. test/xchar-test.cc:66 TEST -references-> type is_formattable include/fmt/base.h:2739
38. include/fmt/chrono.h:1907 detail::chrono_formatter::on_12_hour_time -reads-> method detail::tm_writer::on_12_hour_time include/fmt/chrono.h:1537
39. test/ranges-test.cc:358 TEST -references-> type is_formattable include/fmt/base.h:2739
40. test/format-test.cc:1518 TEST -references-> type detail::is_double_double include/fmt/format.h:732
41. test/gtest/gtest/gtest-spi.h:224 EXPECT_NONFATAL_FAILURE_ON_ALL_THREADS -reads-> class testing::TestPartResult test/gtest/gtest/gtest.h:7873
42. include/fmt/compile.h:39 FMT_COMPILE -reads-> class compiled_string include/fmt/compile.h:20
43. test/module-test.cc:296 TEST -calls-> type string_view include/fmt/base.h:617
44. test/format-test.cc:1189 TEST -calls-> function runtime include/fmt/base.h:2675
45. test/gtest/gmock/gmock.h:8162 GMOCK_INTERNAL_MATCHER -calls-> function testing::internal::UniversalTersePrintTupleFieldsToStrings test/gtest/gtest/gtest.h:6079
46. test/gtest/gtest/gtest.h:4629 testing::internal::FlatTupleBase<FlatTuple<T...>, IndexSequence<Idx...>>::Get -references-> class testing::internal::FlatTuple test/gtest/gtest/gtest.h:4654
47. test/module-test.cc:256 TEST -calls-> function make_format_args include/fmt/base.h:2769
48. test/base-test.cc:345 CHECK_ARG -reads-> type format_context include/fmt/base.h:649
49. test/module-test.cc:189 TEST -calls-> function arg include/fmt/base.h:2791
50. test/module-test.cc:189 TEST -references-> type format_context include/fmt/base.h:649
51. test/gtest/gtest/gtest.h:5283 testing::internal::ProtobufPrinter -references-> class testing::internal::HasDebugStringAndShortDebugString test/gtest/gtest/gtest.h:4273
52. test/base-test.cc:71 TEST -calls-> type string_view include/fmt/base.h:617
53. test/gtest/gtest/gtest.h:5369 testing::internal::PrintWithFallback::Printer -references-> struct testing::internal::FallbackPrinter test/gtest/gtest/gtest.h:5340
54. test/format-test.cc:1101 TEST -calls-> function runtime include/fmt/base.h:2675
55. test/module-test.cc:169 TEST -calls-> method basic_format_args::max_size include/fmt/base.h:2613
56. test/gtest-extra.h:18 FMT_TEST_THROW_ -reads-> class testing::AssertionResult test/gtest/gtest/gtest.h:9830
57. test/gtest/gtest/gtest.h:11825 GTEST_FAIL_AT -reads-> class testing::TestPartResult test/gtest/gtest/gtest.h:7873
58. test/format-test.cc:749 TEST -calls-> function runtime include/fmt/base.h:2675
59. include/fmt/format.h:4054 FMT_STRING_IMPL -calls-> function detail::ignore_unused include/fmt/base.h:362
60. test/format-impl-test.cc:26 TEST -calls-> class detail::bigint include/fmt/format.h:2506
61. test/ranges-test.cc:601 TEST -references-> type TEST::T test/ranges-test.cc:604
62. test/module-test.cc:372 TEST -calls-> method format_int::size include/fmt/format.h:4035
63. include/fmt/base.h:2378 detail::locking<T, void_t<typename formatter<remove_cvref_t<T>>::nonlocking>> -references-> type remove_cvref_t include/fmt/base.h:320
64. test/chrono-test.cc:553 TEST -calls-> function runtime include/fmt/base.h:2675
65. test/module-test.cc:229 TEST -calls-> function vformat_to_n include/fmt/base.h:2833
66. test/gtest/gtest/gtest.h:3896 testing::internal::SuiteApiResolver::Test -references-> class testing::Test test/gtest/gtest/gtest.h:10318
67. test/module-test.cc:342 TEST -references-> type memory_buffer include/fmt/format.h:877
68. test/gtest/gtest/gtest.h:9180 INSTANTIATE_TEST_SUITE_P -reads-> class testing::internal::ParamGenerator test/gtest/gtest/gtest.h:8139
69. test/gtest-extra.h:91 FMT_TEST_WRITE_ -reads-> class testing::AssertionResult test/gtest/gtest/gtest.h:9830
70. include/fmt/chrono.h:1864 detail::chrono_formatter::on_12_hour -reads-> method detail::tm_writer::on_12_hour include/fmt/chrono.h:1505
71. test/format-test.cc:1741 TEST -calls-> function runtime include/fmt/base.h:2675
72. test/module-test.cc:203 TEST -calls-> function make_format_args include/fmt/base.h:2769
73. include/fmt/format.h:4078 FMT_STRING -reads-> struct detail::compile_string include/fmt/base.h:1639
74. test/module-test.cc:306 TEST -references-> type memory_buffer include/fmt/format.h:877
75. test/format-test.cc:674 TEST -calls-> function runtime include/fmt/base.h:2675
76. test/module-test.cc:485 TEST -calls-> method buffered_file::get include/fmt/os.h:210
77. test/gtest/gmock-gtest-all.cc:215 EXPECT_FATAL_FAILURE -reads-> class testing::TestPartResult test/gtest/gtest/gtest.h:7873
78. test/format-test.cc:2336 TEST -calls-> function detail::max_value include/fmt/format.h:393
79. test/format-test.cc:1639 TEST -calls-> type string_view include/fmt/base.h:617
80. test/gtest/gtest/gtest.h:6050 testing::internal::UniversalPrint -references-> type testing::internal::UniversalPrint::T1 test/gtest/gtest/gtest.h:6053
```
