#include <gtest/gtest.h>

#include <string>

#include "tools/graft-transpile/markup_parser.hpp"
#include "tools/graft-transpile/transpiler.hpp"

using namespace graft::transpile;
using graft::TranspileErrorKind;

TEST(Transpiler, EmitsButtonWithAttributeAndTextChild) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<button type=\"button\">Increment</button>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"button\").attribute(\"type\", \"button\")"
            ".child(graft::text_node(\"Increment\")).build()");
}

TEST(Transpiler, EmitsBareBooleanAttribute) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<input disabled />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), "graft::element(\"input\").boolean_attribute(\"disabled\", true).build()");
}

TEST(Transpiler, EmitsBooleanExpressionForBooleanTableName) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<input checked={is_checked} />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"input\").boolean_attribute(\"checked\", is_checked).build()");
}

TEST(Transpiler, EmitsPlainAttributeExpressionAndEvent) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<input value={text} on:input={handler} />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"input\").attribute(\"value\", text).event(\"input\", handler).build()");
}

TEST(Transpiler, EmitsKeyExpression) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<div key={identifier}>text</div>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"div\").key(identifier).child(graft::text_node(\"text\")).build()");
}

TEST(Transpiler, AppliesSvgNamespaceThroughComponentChild) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<svg><Wrapper><path /></Wrapper></svg>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"svg\", \"http://www.w3.org/2000/svg\")"
            ".child(graft::component<WrapperProps>(&Wrapper, WrapperProps{.children = "
            "std::vector<graft::Node>{graft::element(\"path\", \"http://www.w3.org/2000/svg\")"
            ".build()}})).build()");
}

TEST(Transpiler, AppliesMathmlNamespaceToTheWholeMathTree) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<math><mfrac><mi>x</mi></mfrac></math>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  const std::string mathml = "\"http://www.w3.org/1998/Math/MathML\"";
  EXPECT_EQ(result.value(),
            "graft::element(\"math\", " + mathml + ").child(graft::element(\"mfrac\", " + mathml +
                ").child(graft::element(\"mi\", " + mathml +
                ").child(graft::text_node(\"x\")).build()).build()).build()");
}

TEST(Transpiler, AppliesMathmlNamespaceThroughComponentChild) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<math><Wrapper><mi /></Wrapper></math>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  const std::string mathml = "\"http://www.w3.org/1998/Math/MathML\"";
  EXPECT_EQ(result.value(),
            "graft::element(\"math\", " + mathml +
                ").child(graft::component<WrapperProps>(&Wrapper, WrapperProps{.children = "
                "std::vector<graft::Node>{graft::element(\"mi\", " + mathml +
                ").build()}})).build()");
}

TEST(Transpiler, ForeignObjectContentIsHtmlAgain) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<svg><foreignObject><div /></foreignObject></svg>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  const std::string svg = "\"http://www.w3.org/2000/svg\"";
  EXPECT_EQ(result.value(), "graft::element(\"svg\", " + svg + ").child(graft::element(\"foreignObject\", " +
                                svg + ").child(graft::element(\"div\").build()).build()).build()");
}

TEST(Transpiler, StaticXmlnsSetsTheElementNamespace) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{<g xmlns=\"http://www.w3.org/2000/svg\"><path /></g>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"g\", \"http://www.w3.org/2000/svg\")"
            ".attribute(\"xmlns\", \"http://www.w3.org/2000/svg\")"
            ".child(graft::element(\"path\", \"http://www.w3.org/2000/svg\").build()).build()");
}

TEST(Transpiler, AnUnknownXmlnsDoesNotReachChildren) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<div xmlns=\"urn:example\"><p /></div>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"div\", \"urn:example\").attribute(\"xmlns\", \"urn:example\")"
            ".child(graft::element(\"p\").build()).build()");
}

TEST(Transpiler, KeepsGreaterThanInTextAndEscapesText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>a > b \"quoted\"</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").child(graft::text_node(\"a > b \\\"quoted\\\"\")).build()");
}

TEST(Transpiler, KeepsApostropheInText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>it's fine</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").child(graft::text_node(\"it's fine\")).build()");
}

TEST(Transpiler, KeepsUrlSlashesInText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>http://example.com</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").child(graft::text_node(\"http://example.com\")).build()");
}

TEST(Transpiler, KeepsBlockCommentMarkerInText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>a /* b</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").child(graft::text_node(\"a /* b\")).build()");
}

TEST(Transpiler, KeepsClosingBraceInText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>a } b</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").child(graft::text_node(\"a } b\")).build()");
}

TEST(Transpiler, KeepsClosingBraceInNestedText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<div><p>}</p><span>ok</span></div>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"div\")"
            ".child(graft::element(\"p\").child(graft::text_node(\"}\")).build())"
            ".child(graft::element(\"span\").child(graft::text_node(\"ok\")).build()).build()");
}

TEST(Transpiler, KeepsClosingBraceInSvgText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<svg><text>a } b</text></svg>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"svg\", \"http://www.w3.org/2000/svg\")"
            ".child(graft::element(\"text\", \"http://www.w3.org/2000/svg\")"
            ".child(graft::text_node(\"a } b\")).build()).build()");
}

TEST(Transpiler, EmitsProvideWithNestedType) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{<Provide<std::vector<int>> value={values} />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::provide_value<std::vector<int>>(values, std::vector<graft::Node>{})");
}

TEST(Transpiler, RejectsUnterminatedAttributeStringThroughTranspiler) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p title=\"oops>x</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnterminatedString);
  EXPECT_NE(result.error().message().find("byte offset 17"), std::string::npos);
}

TEST(Transpiler, RejectsUnterminatedExpressionChildThroughTranspiler) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>{count");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnterminatedExpression);
  EXPECT_NE(result.error().message().find("byte offset 11"), std::string::npos);
}

TEST(Transpiler, RejectsUnterminatedCharLiteralInExpressionThroughTranspiler) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>{'a}</p>}");
  ASSERT_FALSE(result.has_value());
  // An unterminated char literal is reported as an unterminated
  // expression, matching MarkupParser::parse_expression.
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnterminatedExpression);
}

TEST(Transpiler, EmitsExpressionChildVerbatim) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<div>{count}</div>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), "graft::element(\"div\").child(count).build()");
}

TEST(Transpiler, AppliesSvgNamespaceToAllDescendants) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<svg><g><path /></g></svg>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"svg\", \"http://www.w3.org/2000/svg\")"
            ".child(graft::element(\"g\", \"http://www.w3.org/2000/svg\")"
            ".child(graft::element(\"path\", \"http://www.w3.org/2000/svg\").build()).build())"
            ".build()");
}

TEST(Transpiler, ReturnsSourceWithoutHtmlBlockUnchanged) {
  const Transpiler transpiler;
  const std::string source = "Node make_node() { return text_node(\"plain\"); }\n";
  const auto result = transpiler.transpile(source);
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), source);
}

TEST(Transpiler, LeavesHtmlBlockInsideStringLiteralUntouched) {
  const Transpiler transpiler;
  const std::string source = "const char* sample = \"@markup{<p>nope</p>}\";";
  const auto result = transpiler.transpile(source);
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), source);
}

TEST(Transpiler, LeavesHtmlBlockInsideCommentsUntouched) {
  const Transpiler transpiler;
  const std::string source = "// @markup{<p>nope</p>}\n/* @markup{<p>nope</p>} */\n";
  const auto result = transpiler.transpile(source);
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), source);
}

TEST(Transpiler, BalancesBracesInsideExpressionStringLiteral) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>{label(\"}\")}</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").child(label(\"}\")).build()");
}

TEST(Transpiler, TranspilesMultipleBlocksInOneSource) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("auto first = @markup{<p>one</p>}; auto second = @markup{<p>two</p>};");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "auto first = graft::element(\"p\").child(graft::text_node(\"one\")).build(); "
            "auto second = graft::element(\"p\").child(graft::text_node(\"two\")).build();");
}

TEST(Transpiler, RejectsDuplicateAttribute) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p id=\"one\" id=\"two\">x</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::DuplicateAttribute);
  EXPECT_NE(result.error().message().find("byte offset 20"), std::string::npos);
}

TEST(Transpiler, RejectsSecondKey) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p key={first} key={second}>x</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::DuplicateAttribute);
}

TEST(Transpiler, RejectsUnterminatedHtmlBlockAtEndOfFile) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>never closed");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnterminatedTag);
  EXPECT_NE(result.error().message().find("byte offset 0"), std::string::npos);
}

TEST(MarkupParser, RejectsUnterminatedExpression) {
  const MarkupParser parser{"<p>{count</p>", 0};
  const auto result = parser.parse();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnterminatedExpression);
}

TEST(MarkupParser, RejectsUnterminatedString) {
  const MarkupParser parser{"<p title=\"oops>x</p>", 0};
  const auto result = parser.parse();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnterminatedString);
  EXPECT_NE(result.error().message().find("byte offset 9"), std::string::npos);
}

TEST(Transpiler, ReportsOffsetAfterLeadingCode) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("auto a = 1; @markup{<p id=\"one\" id=\"two\">x</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::DuplicateAttribute);
  EXPECT_NE(result.error().message().find("byte offset 32"), std::string::npos);
}

TEST(Transpiler, RejectsGenericNonProviderTag) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Widget<int> value={n} />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedTag);
}

TEST(Transpiler, EscapesRawControlCharactersInAttributeString) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p title=\"one\ntwo\">x</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").attribute(\"title\", \"one\\ntwo\")"
            ".child(graft::text_node(\"x\")).build()");
}

TEST(Transpiler, EmitsComponentWithMixedAttributes) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Counter count={number} label=\"Hi\" active />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::component<CounterProps>(&Counter, CounterProps{.count = number, "
            ".label = std::string{\"Hi\"}, .active = true})");
}

TEST(Transpiler, EmitsComponentChildrenLast) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Counter count={number}>child text</Counter>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::component<CounterProps>(&Counter, CounterProps{.count = number, "
            ".children = std::vector<graft::Node>{graft::text_node(\"child text\")}})");
}

TEST(Transpiler, EmitsChildrenAttributeLast) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Counter children={nodes} count={n} />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::component<CounterProps>(&Counter, CounterProps{.count = n, .children = nodes})");
}

TEST(Transpiler, DoesNotTreatDigitSeparatorAsCharacterLiteral) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("auto n = 1'000; auto node = @markup{<p>x</p>};");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "auto n = 1'000; auto node = graft::element(\"p\")"
            ".child(graft::text_node(\"x\")).build();");
}

TEST(Transpiler, DoesNotTreatHexDigitSeparatorAsCharacterLiteral) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("auto value = 0xDE'AD; auto node = @markup{<p>x</p>};");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "auto value = 0xDE'AD; auto node = graft::element(\"p\")"
            ".child(graft::text_node(\"x\")).build();");
}

TEST(Transpiler, DoesNotTreatHexDigitSeparatorInsideExpression) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>{value(0xDE'AD)}</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), "graft::element(\"p\").child(value(0xDE'AD)).build()");
}

TEST(Transpiler, DoesNotTreatMultiSeparatorHexAsCharacterLiteral) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("auto value = 0xAB'CD'EF; auto node = @markup{<p>x</p>};");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "auto value = 0xAB'CD'EF; auto node = graft::element(\"p\")"
            ".child(graft::text_node(\"x\")).build();");
}

TEST(Transpiler, DoesNotTreatUppercaseHexDigitSeparatorInsideExpression) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>{value(0XAB'CD'EF)}</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), "graft::element(\"p\").child(value(0XAB'CD'EF)).build()");
}

TEST(Transpiler, AcceptsWhitespaceBeforeProvideType) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Provide<Theme> value={theme} />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::provide_value<Theme>(theme, std::vector<graft::Node>{})");
}

TEST(Transpiler, RejectsStringValuedChildrenAttribute) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Wrapper children=\"nodes\" />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedAttribute);
}

TEST(Transpiler, RejectsBareChildrenAttribute) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Wrapper children />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedAttribute);
}

TEST(Transpiler, Rejects129NestedSelfClosingElements) {
  std::string source = "@markup{";
  for (int nesting = 0; nesting < 128; ++nesting) {
    source += "<div>";
  }
  source += "<div />";
  for (int nesting = 0; nesting < 128; ++nesting) {
    source += "</div>";
  }
  source += "}";
  const Transpiler transpiler;
  const auto result = transpiler.transpile(source);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, RejectsChildrenAttributeWithMarkupChildren) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Wrapper children={nodes}>inner</Wrapper>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::DuplicateAttribute);
}

TEST(Transpiler, RejectsNestingDeeperThan128Elements) {
  std::string source = "@markup{";
  for (int nesting = 0; nesting < 129; ++nesting) {
    source += "<div>";
  }
  source += "x";
  for (int nesting = 0; nesting < 129; ++nesting) {
    source += "</div>";
  }
  source += "}";
  const Transpiler transpiler;
  const auto result = transpiler.transpile(source);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, AcceptsExactly128NestedElements) {
  std::string source = "@markup{";
  for (int nesting = 0; nesting < 128; ++nesting) {
    source += "<div>";
  }
  source += "x";
  for (int nesting = 0; nesting < 128; ++nesting) {
    source += "</div>";
  }
  source += "}";
  const Transpiler transpiler;
  const auto result = transpiler.transpile(source);
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_TRUE(result.value().starts_with("graft::element(\"div\")"));
}

TEST(Transpiler, RejectsLowercaseGenericTag) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<div<int> />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedTag);
}

TEST(Transpiler, EmitsComponentKeyAsThirdArgument) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Counter key={identifier} count={number} />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::component<CounterProps>(&Counter, CounterProps{.count = number}, identifier)");
}

TEST(Transpiler, EmitsComponentKeyWithNoProps) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Counter key={identifier} />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::component<CounterProps>(&Counter, CounterProps{}, identifier)");
}

TEST(Transpiler, EmitsComponentKeyWithChildren) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{<Counter key={identifier} count={number}>child text</Counter>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::component<CounterProps>(&Counter, CounterProps{.count = number, "
            ".children = std::vector<graft::Node>{graft::text_node(\"child text\")}}, identifier)");
}

TEST(Transpiler, EmitsComponentKeyBetweenOtherAttributes) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{<Counter count={number} key={identifier} label=\"Hi\" />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::component<CounterProps>(&Counter, CounterProps{.count = number, "
            ".label = std::string{\"Hi\"}}, identifier)");
}

TEST(Transpiler, RejectsBareComponentKey) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Counter key />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("expected an expression value"), std::string::npos);
  EXPECT_NE(result.error().message().find("byte offset 17"), std::string::npos);
}

TEST(Transpiler, RejectsStringValuedComponentKey) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Counter key=\"id\" />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("expected an expression value"), std::string::npos);
  EXPECT_NE(result.error().message().find("byte offset 17"), std::string::npos);
}

TEST(Transpiler, RejectsTwoComponentKeys) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Counter key={one} key={two} />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::DuplicateAttribute);
}

TEST(Transpiler, EmitsProvide) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{<Provide<Theme> value={theme}><p>inside</p></Provide>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::provide_value<Theme>(theme, std::vector<graft::Node>"
            "{graft::element(\"p\").child(graft::text_node(\"inside\")).build()})");
}

TEST(Transpiler, RejectsSecondAttributeOnProvide) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{<Provide<Theme> value={theme} extra={value} />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedAttribute);
}

TEST(Transpiler, RejectsProvideWithoutValue) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Provide<Theme> />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedAttribute);
}

TEST(Transpiler, EmitsProvideWithEmptySelfClosingChildren) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Provide<Theme> value={theme} />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::provide_value<Theme>(theme, std::vector<graft::Node>{})");
}

TEST(Transpiler, EmitsProvideWithEmptyPairedChildren) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{<Provide<Theme> value={theme}></Provide>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::provide_value<Theme>(theme, std::vector<graft::Node>{})");
}

TEST(Transpiler, EmitsChildrenOnlyComponent) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Wrapper>inner</Wrapper>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::component<WrapperProps>(&Wrapper, WrapperProps{.children = "
            "std::vector<graft::Node>{graft::text_node(\"inner\")}})");
}

TEST(Transpiler, EmitsEmptyPropsComponent) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Spacer />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), "graft::component<SpacerProps>(&Spacer, SpacerProps{})");
}

TEST(Transpiler, RejectsEventOnComponent) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Counter on:click={handler} />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedAttribute);
}

TEST(Transpiler, RejectsDuplicateComponentAttribute) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Counter count={one} count={two} />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::DuplicateAttribute);
}

TEST(Transpiler, RejectsDuplicateValueAttribute) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<Provide<Theme> value={first} value={second} />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::DuplicateAttribute);
}

TEST(Transpiler, RejectsStringValuedProvideAttribute) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Provide<Theme> value=\"theme\" />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, EscapesNewlineTabAndBackslashInText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>one\ntwo\tthree\\four</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").child(graft::text_node(\"one\\ntwo\\tthree\\\\four\")).build()");
}

TEST(Transpiler, RejectsEmptyExpressionChild) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>{}</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, RejectsEmptyExpressionAttribute) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p title={}>x</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, RejectsBlockCommentOnlyExpressionChild) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>{ /* x */ }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, RejectsLineCommentOnlyExpressionChild) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>{ // x\n}</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, RejectsCommentOnlyExpressionAttribute) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p title={ /* x */ }>y</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, SkipsCommentInsideExpression) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>{ /* } */ count }</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").child(/* } */ count).build()");
}

TEST(Transpiler, BalancesBracesInsideExpressionCharLiteral) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>{label('}')}</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").child(label('}')).build()");
}

TEST(Transpiler, RejectsColonInNonEventAttributeName) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p foo:bar=\"x\">y</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, RejectsDigitStartingEventName) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p on:1click={handler}>y</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, RejectsTwoTopLevelNodes) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>one</p><p>two</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, RejectsUnclosedVoidElement) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<input>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnterminatedTag);
}

TEST(Transpiler, RejectsMismatchedClosingTag) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<div></span>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, EmitsFragmentDirective) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@fragment { <p>a</p> <span>b</span> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::fragment(std::vector<graft::Node>{graft::element(\"p\")"
            ".child(graft::text_node(\"a\")).build(), graft::element(\"span\")"
            ".child(graft::text_node(\"b\")).build()})");
}

TEST(Transpiler, EmitsFragmentDirectiveUnderSvgNamespace) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<svg>@fragment { <path /> }</svg>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"svg\", \"http://www.w3.org/2000/svg\")"
            ".child(graft::fragment(std::vector<graft::Node>{graft::element(\"path\", "
            "\"http://www.w3.org/2000/svg\").build()})).build()");
}

TEST(Transpiler, EmitsConditionalDirective) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@if (ready) { <p>yes</p> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "(ready ? graft::element(\"p\").child(graft::text_node(\"yes\")).build() : "
            "graft::fragment(std::vector<graft::Node>{}))");
}

TEST(Transpiler, EmitsConditionalWithElseDirective) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@if (ready) { <p>yes</p> } @else { <p>no</p> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "(ready ? graft::element(\"p\").child(graft::text_node(\"yes\")).build() : "
            "graft::element(\"p\").child(graft::text_node(\"no\")).build())");
}

TEST(Transpiler, EmitsConditionalWithMultipleChildren) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@if (ready) { <p>a</p><span>b</span> } @else { <em>none</em> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "(ready ? graft::fragment(std::vector<graft::Node>{graft::element(\"p\")"
            ".child(graft::text_node(\"a\")).build(), graft::element(\"span\")"
            ".child(graft::text_node(\"b\")).build()}) : graft::element(\"em\")"
            ".child(graft::text_node(\"none\")).build())");
}

TEST(Transpiler, EmitsForDirective) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@for (const auto& item : items) { <li key={item.id}>{text_node(item.name)}</li> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::fragment([&]() { std::vector<graft::Node> graft_loop_nodes_0; "
            "for (const auto& item : items) { graft_loop_nodes_0.push_back(graft::element(\"li\")"
            ".key(item.id).child(text_node(item.name)).build()); } return graft_loop_nodes_0; }())");
}

TEST(Transpiler, EmitsForDirectiveWithMultipleBodyNodes) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@for (const auto& item : items) { <p>{text_node(item)}</p><span /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::fragment([&]() { std::vector<graft::Node> graft_loop_nodes_0; "
            "for (const auto& item : items) { graft_loop_nodes_0.push_back(graft::element(\"p\")"
            ".child(text_node(item)).build()); graft_loop_nodes_0.push_back(graft::element(\"span\")"
            ".build()); } return graft_loop_nodes_0; }())");
}

TEST(Transpiler, TranspilesNestedDirectives) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@if (ready) { @fragment { <p>a</p> } }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "(ready ? graft::fragment(std::vector<graft::Node>{graft::element(\"p\")"
            ".child(graft::text_node(\"a\")).build()}) : "
            "graft::fragment(std::vector<graft::Node>{}))");
}

TEST(Transpiler, KeepsClosingBraceInTextInsideDirective) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@if (ready) { <p>}</p> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "(ready ? graft::element(\"p\").child(graft::text_node(\"}\")).build() : "
            "graft::fragment(std::vector<graft::Node>{}))");
}

TEST(Transpiler, KeepsAtSignInsideText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>email@example.com</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").child(graft::text_node(\"email@example.com\")).build()");
}

TEST(Transpiler, RejectsUnknownDirective) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@switch (x) { }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedTag);
}

TEST(Transpiler, RejectsStrayElseDirective) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@else { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("unexpected @else"), std::string::npos);
}

TEST(Transpiler, RejectsSecondElseDirective) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@if (ready) { <p>a</p> } @else { <p>b</p> } @else { <p>c</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("unexpected @else"), std::string::npos);
}

TEST(Transpiler, RejectsElseWithoutBody) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@if (ready) { <p>a</p> } @else <p>b</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive body"), std::string::npos);
}

TEST(Transpiler, RejectsEmptyCondition) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@if () { <p>a</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("condition"), std::string::npos);
}

TEST(Transpiler, RejectsEmptyForHeader) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@for () { <p>a</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("header"), std::string::npos);
}

TEST(Transpiler, RejectsUnterminatedDirectiveHeader) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@if (ready { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnterminatedExpression);
}

TEST(MarkupParser, RejectsUnterminatedDirectiveBody) {
  const MarkupParser parser{"@fragment { <p>x</p>", 0};
  const auto result = parser.parse();
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnterminatedTag);
}

TEST(Transpiler, RejectsUnterminatedDirectiveBody) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@if (ready) { <p>x</p>");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnterminatedTag);
  EXPECT_NE(result.error().message().find("unterminated directive"), std::string::npos);
  EXPECT_NE(result.error().message().find("byte offset 8"), std::string::npos);
}

TEST(Transpiler, EmitsSuspenseDirective) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@suspense (fallback = spinner()) { <p>loaded</p> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::suspense(spinner(), std::vector<graft::Node>{graft::element(\"p\")"
            ".child(graft::text_node(\"loaded\")).build()})");
}

TEST(Transpiler, EmitsSuspenseWithMultipleChildren) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@suspense (fallback = spinner()) { <p>a</p><p>b</p> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::suspense(spinner(), std::vector<graft::Node>{graft::element(\"p\")"
            ".child(graft::text_node(\"a\")).build(), graft::element(\"p\")"
            ".child(graft::text_node(\"b\")).build()})");
}

TEST(Transpiler, EmitsPortalDirective) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@portal (target = overlay_host) { <div class=\"toast\">Hi</div> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::portal(graft::element(\"div\").attribute(\"class\", \"toast\")"
            ".child(graft::text_node(\"Hi\")).build(), overlay_host)");
}

TEST(Transpiler, EmitsPortalWithMultipleChildren) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@portal (target = overlay_host) { <b>a</b><i>b</i> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::portal(graft::fragment(std::vector<graft::Node>{graft::element(\"b\")"
            ".child(graft::text_node(\"a\")).build(), graft::element(\"i\")"
            ".child(graft::text_node(\"b\")).build()}), overlay_host)");
}

TEST(Transpiler, EmitsElementRefAttribute) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{<input id=\"name\" element_ref={input_handle} />}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"input\").attribute(\"id\", \"name\")"
            ".element_ref(input_handle).build()");
}

TEST(Transpiler, RejectsBareElementRefAttribute) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<input element_ref />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("expected an expression value"), std::string::npos);
}

TEST(Transpiler, RejectsElementRefOnComponent) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<Counter element_ref={handle} />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedAttribute);
}

TEST(Transpiler, RejectsMissingSuspenseFallback) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@suspense () { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, RejectsUnknownPortalArgument) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@portal (before = host) { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedAttribute);
}

TEST(Transpiler, RejectsDuplicateDirectiveArgument) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@portal (target = overlay_host, target = other_host) { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::DuplicateAttribute);
}

TEST(Transpiler, RejectsStringElementRefAttribute) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<input element_ref=\"handle\" />}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("expected an expression value"), std::string::npos);
}

TEST(Transpiler, RejectsDuplicateArgumentAtTokenOffset) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@portal (target = overlay_host, target = other_host) { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::DuplicateAttribute);
  EXPECT_NE(result.error().message().find("at byte offset 40"), std::string::npos);
}

TEST(Transpiler, RejectsDoubleEqualsDirectiveArgument) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@suspense (fallback == spinner()) { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, EmitsPortalWithTemplateArgument) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@portal (target = std::pair<int, int>{}) { <p>x</p> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::portal(graft::element(\"p\").child(graft::text_node(\"x\")).build(), "
            "std::pair<int, int>{})");
}

TEST(Transpiler, RejectsUnparenthesizedSuspenseHeader) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@suspense { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, RejectsUnparenthesizedPortalHeader) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@portal { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
}

TEST(Transpiler, RejectsUnclosedSuspenseHeader) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@suspense (fallback = spinner() { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnterminatedExpression);
}

TEST(Transpiler, RejectsUnclosedPortalHeader) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@portal (target = host { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnterminatedExpression);
}

TEST(Transpiler, RejectsElementRefOnProvide) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<Provide<int> value={value} element_ref={handle}><p>x</p></Provide>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedAttribute);
  EXPECT_NE(result.error().message().find("element_ref is only supported on elements"),
            std::string::npos);
}

TEST(Transpiler, EmitsSuspenseWithNoChildren) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@suspense (fallback = spinner()) { }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), "graft::suspense(spinner(), std::vector<graft::Node>{})");
}

TEST(Transpiler, EmitsPortalWithNoChildren) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@portal (target = host) { }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), "graft::portal(graft::fragment(std::vector<graft::Node>{}), host)");
}

TEST(Transpiler, KeepsRefAttributeOrdinary) {
  const Transpiler transpiler;
  const auto expression_result = transpiler.transpile("@markup{<input ref={handle} />}");
  ASSERT_TRUE(expression_result.has_value()) << expression_result.error().message();
  EXPECT_EQ(expression_result.value(),
            "graft::element(\"input\").attribute(\"ref\", handle).build()");
  const auto string_result = transpiler.transpile("@markup{<input ref=\"handle\" />}");
  ASSERT_TRUE(string_result.has_value()) << string_result.error().message();
  EXPECT_EQ(string_result.value(),
            "graft::element(\"input\").attribute(\"ref\", \"handle\").build()");
}

TEST(Transpiler, RejectsTrailingCommaSuspenseArgument) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@suspense (fallback = spinner(),) { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("named argument"), std::string::npos);
}

TEST(Transpiler, RejectsTrailingCommaPortalArgument) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{@portal (target = host,) { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("named argument"), std::string::npos);
}

TEST(Transpiler, RejectsRepeatedCommaDirectiveArgument) {
  const Transpiler transpiler;
  const auto adjacent = transpiler.transpile(
      "@markup{@portal (target = host,, target = other) { <p>x</p> }}");
  ASSERT_FALSE(adjacent.has_value());
  EXPECT_EQ(adjacent.error().kind(), TranspileErrorKind::UnexpectedToken);
  const auto spaced = transpiler.transpile(
      "@markup{@portal (target = host, , target = other) { <p>x</p> }}");
  ASSERT_FALSE(spaced.has_value());
  EXPECT_EQ(spaced.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(spaced.error().message().find("named argument"), std::string::npos);
}

TEST(Transpiler, EmitsConditionalDirectiveWithLineComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@if (ready // check\n) { <p>yes</p> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "(ready ? graft::element(\"p\").child(graft::text_node(\"yes\")).build() : "
            "graft::fragment(std::vector<graft::Node>{}))");
}

TEST(Transpiler, EmitsConditionalDirectiveWithBlockComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@if (ready /* check */) { <p>yes</p> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "(ready ? graft::element(\"p\").child(graft::text_node(\"yes\")).build() : "
            "graft::fragment(std::vector<graft::Node>{}))");
}

TEST(Transpiler, EmitsConditionalDirectiveWithCommentsAndLiterals) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@if (url == \"http://x\"/* url */&& marker == \"/*\"/* marker */&& "
      "slash == '/'/* slash */) { <p>yes</p> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "(url == \"http://x\" && marker == \"/*\" && slash == '/' ? "
            "graft::element(\"p\").child(graft::text_node(\"yes\")).build() : "
            "graft::fragment(std::vector<graft::Node>{}))");
}

TEST(Transpiler, StripsCommentsBetweenTokensInConditionalHeader) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@if (left/* a */&&/* b */right) { <p>yes</p> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "(left && right ? graft::element(\"p\").child(graft::text_node(\"yes\")).build() : "
            "graft::fragment(std::vector<graft::Node>{}))");
}

TEST(Transpiler, EmitsConditionalDirectiveWithLineCommentBetweenTokens) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@if (left// a\n&& right) { <p /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "(left \n&& right ? graft::element(\"p\").build() : "
            "graft::fragment(std::vector<graft::Node>{}))");
}

TEST(Transpiler, EmitsForDirectiveWithLineComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@for (const auto& item : items // check\n) { <li /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::fragment([&]() { std::vector<graft::Node> graft_loop_nodes_0; "
            "for (const auto& item : items) { graft_loop_nodes_0.push_back("
            "graft::element(\"li\").build()); } return graft_loop_nodes_0; }())");
}

TEST(Transpiler, EmitsForDirectiveWithBlockComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@for (const auto& item : items/* check */) { <li /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::fragment([&]() { std::vector<graft::Node> graft_loop_nodes_0; "
            "for (const auto& item : items) { graft_loop_nodes_0.push_back("
            "graft::element(\"li\").build()); } return graft_loop_nodes_0; }())");
}

TEST(Transpiler, EmitsPortalDirectiveWithLineComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@portal (target = host // check\n) { <p /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), "graft::portal(graft::element(\"p\").build(), host)");
}

TEST(Transpiler, EmitsPortalDirectiveWithBlockComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@portal (target = host/* check */) { <p /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), "graft::portal(graft::element(\"p\").build(), host)");
}

TEST(Transpiler, EmitsPortalDirectiveWithCommentsAroundArgument) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@portal (/* lead */target/* eq */=/* val */host/* tail */) { <p /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), "graft::portal(graft::element(\"p\").build(), host)");
}

TEST(Transpiler, EmitsPortalDirectiveWithLiteralTargetAndComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@portal (target = lookup(\"/*\")/* check */) { <p /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::portal(graft::element(\"p\").build(), lookup(\"/*\"))");
}

TEST(Transpiler, EmitsSuspenseDirectiveWithLineComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@suspense (fallback = spinner() // check\n) { <p /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::suspense(spinner(), std::vector<graft::Node>{"
            "graft::element(\"p\").build()})");
}

TEST(Transpiler, EmitsSuspenseDirectiveWithBlockComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@suspense (fallback = spinner()/* check */) { <p /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::suspense(spinner(), std::vector<graft::Node>{"
            "graft::element(\"p\").build()})");
}

TEST(Transpiler, EmitsSuspenseDirectiveWithCommentAndLiteralFallback) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@suspense (fallback = /* c */ banner(\"http://x\")) { <p /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::suspense(banner(\"http://x\"), std::vector<graft::Node>{"
            "graft::element(\"p\").build()})");
}

TEST(Transpiler, RejectsDuplicatePortalArgumentAfterBlockComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@portal (target = host, /* note, */ target = other) { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::DuplicateAttribute);
}

TEST(Transpiler, RejectsDuplicatePortalArgumentAfterLineComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@portal (target = host, // note,\n target = other) { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::DuplicateAttribute);
}

TEST(Transpiler, RejectsUnknownPortalArgumentAfterBlockComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@portal (target = host, /* note, */ before = other) { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedAttribute);
}

TEST(Transpiler, RejectsUnknownPortalArgumentAfterLineComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@portal (target = host, // note,\n before = other) { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnsupportedAttribute);
}

TEST(Transpiler, RejectsBareSecondPortalArgument) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@portal (target = host, other) { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("named argument"), std::string::npos);
}

TEST(Transpiler, RejectsQuotedSecondSuspenseArgument) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@suspense (fallback = spinner(), \"k\") { <p>x</p> }}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("named argument"), std::string::npos);
}

TEST(Transpiler, EmitsPortalWithStringArgumentContainingComma) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@portal (target = lookup(\"a,b\")) { <p /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::portal(graft::element(\"p\").build(), lookup(\"a,b\"))");
}

TEST(Transpiler, EmitsPortalWithNestedTemplateArgument) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{@portal (target = std::map<int, std::pair<int, int>>{}) { <p /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::portal(graft::element(\"p\").build(), "
            "std::map<int, std::pair<int, int>>{})");
}

TEST(Transpiler, EmitsPortalWithCommentContainingComma) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@portal (target = /* , */ host) { <p /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), "graft::portal(graft::element(\"p\").build(), host)");
}

TEST(Transpiler, EmitsPortalWithSubscriptArgumentContainingComma) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{@portal (target = table[1, 2]) { <p /> }}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(), "graft::portal(graft::element(\"p\").build(), table[1, 2])");
}

TEST(Transpiler, RejectsBlockCommentBeforeElseDirective) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<div>@if (ready) { <p>a</p> } /* note */ @else { <p>b</p> }</div>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("unexpected @else"), std::string::npos);
}

TEST(Transpiler, RejectsLineCommentBeforeElseDirective) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<div>@if (ready) { <p>a</p> } // note\n@else { <p>b</p> }</div>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("unexpected @else"), std::string::npos);
}

TEST(Transpiler, RejectsSecondElseDirectiveAfterBlockComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<div>@if (ready) { <p>a</p> } @else { <p>b</p> } /* note */ @else { <p>c</p> }"
      "</div>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("unexpected @else"), std::string::npos);
}

TEST(Transpiler, RejectsDirectiveAfterTextWithParenthesizedHeader) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{<p>hello @if (ready) { <span>yes</span> }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive @if"), std::string::npos);
}

TEST(Transpiler, RejectsDirectiveAfterTextWithBraceBody) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{<p>hello @fragment { <span>yes</span> }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive @fragment"), std::string::npos);
}

TEST(Transpiler, KeepsBareDirectiveNameInText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>meet @if you can</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").child(graft::text_node(\"meet @if you can\")).build()");
}

TEST(Transpiler, RejectsBlockCommentSeparatedIfAfterText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<p>hello @if /* note */ (ready) { <span>yes</span> }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive @if"), std::string::npos);
}

TEST(Transpiler, RejectsLineCommentSeparatedIfAfterText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<p>hello @if // note\n (ready) { <span>yes</span> }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive @if"), std::string::npos);
}

TEST(Transpiler, RejectsBlockCommentSeparatedFragmentAfterText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<p>hello @fragment /* note */ { <span>yes</span> }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive @fragment"), std::string::npos);
}

TEST(Transpiler, RejectsSecondElseDirectiveAfterLineComment) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<div>@if (ready) { <p>a</p> } @else { <p>b</p> } // note\n"
      "@else { <p>c</p> }</div>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("unexpected @else"), std::string::npos);
}

TEST(Transpiler, RejectsForDirectiveAfterTextWithParenthesizedHeader) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<p>hello @for (const auto& item : items) { <span>yes</span> }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive @for"), std::string::npos);
}

TEST(Transpiler, RejectsSuspenseDirectiveAfterTextWithParenthesizedHeader) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<p>hello @suspense (fallback = spinner()) { <span>yes</span> }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive @suspense"), std::string::npos);
}

TEST(Transpiler, RejectsPortalDirectiveAfterTextWithParenthesizedHeader) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<p>hello @portal (target = host) { <span>yes</span> }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive @portal"), std::string::npos);
}

TEST(Transpiler, RejectsElseDirectiveAfterTextWithBraceBody) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<p>hello @else { <span>yes</span> }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive @else"), std::string::npos);
}

TEST(Transpiler, RejectsUnknownDirectiveAfterTextWithParenthesizedHeader) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<p>hello @foo (x) { <span>yes</span> }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive @foo"), std::string::npos);
}

TEST(Transpiler, RejectsUnknownDirectiveAfterTextWithBraceBody) {
  const Transpiler transpiler;
  const auto result =
      transpiler.transpile("@markup{<p>hello @foo { <span>yes</span> }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive @foo"), std::string::npos);
}

TEST(Transpiler, RejectsCommentSeparatedUnknownDirectiveAfterText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile(
      "@markup{<p>hello @foo /* note */ (x) { <span>yes</span> }</p>}");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), TranspileErrorKind::UnexpectedToken);
  EXPECT_NE(result.error().message().find("directive @foo"), std::string::npos);
}

TEST(Transpiler, KeepsBareUnknownDirectiveNameInText) {
  const Transpiler transpiler;
  const auto result = transpiler.transpile("@markup{<p>hello @foo bar</p>}");
  ASSERT_TRUE(result.has_value()) << result.error().message();
  EXPECT_EQ(result.value(),
            "graft::element(\"p\").child(graft::text_node(\"hello @foo bar\")).build()");
}
