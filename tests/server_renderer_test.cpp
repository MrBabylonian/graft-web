// Server rendering: a Node tree to an HTML string, with no host
// document. Output must survive an HTML parser unchanged, which is
// what hydration relies on.
#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "node_factories.hpp"
#include "graft/builder.hpp"
#include "graft/component.hpp"
#include "graft/context.hpp"
#include "graft/hooks.hpp"
#include "graft/suspense.hpp"
#include "graft/failure_reporter.hpp"
#include "graft/server_renderer.hpp"
#include "graft/state.hpp"

using namespace graft;
using graft::test::fragment_of;

namespace {

}  // namespace

TEST(ServerRenderer, RendersElementsWithAttributesAndChildren) {
  const Node tree = element("div")
                        .attribute("class", "card")
                        .attribute("id", "main")
                        .child(element("p").child(text_node("hello")).build())
                        .build();
  EXPECT_EQ(render_to_string(tree), R"(<div class="card" id="main"><p>hello</p></div>)");
}

TEST(ServerRenderer, EscapesAttributeValues) {
  const Node tree = element("a").attribute("title", R"(a & "b" <c>)").build();
  EXPECT_EQ(render_to_string(tree), R"(<a title="a &amp; &quot;b&quot; &lt;c&gt;"></a>)");
}

TEST(ServerRenderer, RendersBooleanAttributesWithoutValue) {
  const Node tree = element("input").attribute("type", "checkbox").boolean_attribute("checked", true).build();
  EXPECT_EQ(render_to_string(tree), R"(<input type="checkbox" checked>)");
}

TEST(ServerRenderer, EmptyAttributeValueStaysExplicit) {
  const Node tree = element("div").attribute("data-x", "").build();
  EXPECT_EQ(render_to_string(tree), R"(<div data-x=""></div>)");
}

TEST(ServerRenderer, VoidElementsHaveNoClosingTag) {
  const Node tree = element("p")
                        .child(text_node("a"))
                        .child(element("br").build())
                        .child(element("img").attribute("src", "x.png").build())
                        .build();
  EXPECT_EQ(render_to_string(tree), R"(<p>a<br><img src="x.png"></p>)");
}

TEST(ServerRenderer, EscapesText) {
  const Node tree = element("p").child(text_node("1 < 2 & 3 > 0")).build();
  EXPECT_EQ(render_to_string(tree), "<p>1 &lt; 2 &amp; 3 &gt; 0</p>");
}

TEST(ServerRenderer, ScriptAndStyleTextIsNotEscaped) {
  const Node tree = element("div")
                        .child(element("style").child(text_node("a > b { color: red }")).build())
                        .child(element("script").child(text_node("if (a && b) {}")).build())
                        .build();
  EXPECT_EQ(render_to_string(tree),
            "<div><style>a > b { color: red }</style><script>if (a && b) {}</script></div>");
}

TEST(ServerRenderer, SeparatesAdjacentTextNodesWithEmptyComment) {
  const Node tree = element("p")
                        .child(text_node("a"))
                        .child(text_node("b"))
                        .child(element("b").build())
                        .child(text_node("c"))
                        .build();
  EXPECT_EQ(render_to_string(tree), "<p>a<!---->b<b></b>c</p>");
}

TEST(ServerRenderer, SeparatesAdjacentTextAcrossFragmentAndComponentBoundaries) {
  const Node tree = element("p")
                        .child(fragment_of({text_node("a")}))
                        .child(component_of([] { return text_node("b"); }))
                        .child(text_node("c"))
                        .build();
  EXPECT_EQ(render_to_string(tree), "<p>a<!---->b<!---->c</p>");
}

TEST(ServerRenderer, EmptyTextRendersNothing) {
  const Node tree = element("p").child(text_node("")).child(text_node("a")).child(text_node("")).build();
  EXPECT_EQ(render_to_string(tree), "<p>a</p>");
}

TEST(ServerRenderer, FragmentsAndContextsAreTransparent) {
  const Node tree = element("ul")
                        .child(fragment_of({element("li").child(text_node("1")).build(),
                                            element("li").child(text_node("2")).build()}))
                        .child(provide_value<int>(1, {element("li").child(text_node("3")).build()}))
                        .build();
  EXPECT_EQ(render_to_string(tree), "<ul><li>1</li><li>2</li><li>3</li></ul>");
}

TEST(ServerRenderer, ComponentsRenderWithTheirHooks) {
  const Node tree = element("div")
                        .child(component_of([] {
                          const auto count = use_state<int>(41);
                          return element("span").child(text_node(std::to_string(count.get() + 1))).build();
                        }))
                        .build();
  EXPECT_EQ(render_to_string(tree), "<div><span>42</span></div>");
}

TEST(ServerRenderer, EffectsDoNotRunOnTheServer) {
  int effect_runs{0};
  const Node tree = component_of([&effect_runs] {
    use_effect(
        [&effect_runs]() -> EffectBody { return EffectBody{.run = [&effect_runs] { ++effect_runs; }}; },
        no_dependencies());
    return text_node("x");
  });
  EXPECT_EQ(render_to_string(tree), "x");
  EXPECT_EQ(effect_runs, 0);
}

TEST(ServerRenderer, ContextFlowsToDescendantComponents) {
  const Node tree = component_of([] {
    provide_context<std::string>(ComponentScope::current(), std::string{"themed"});
    return element("div")
        .child(component_of([] {
          const auto theme = use_context<std::string>();
          return text_node(theme.value_or("none"));
        }))
        .build();
  });
  EXPECT_EQ(render_to_string(tree), "<div>themed</div>");
}

TEST(ServerRenderer, PortalsRenderNothing) {
  const Node tree = element("div")
                        .child(text_node("a"))
                        .child(portal(text_node("away"), DomNodeId{99}))
                        .child(text_node("b"))
                        .build();
  EXPECT_EQ(render_to_string(tree), "<div>a<!---->b</div>");
}

TEST(ServerRenderer, KeepsLeadingNewlineInPreformattedText) {
  const Node tree = element("pre").child(text_node("\nline")).build();
  EXPECT_EQ(render_to_string(tree), "<pre>\n\nline</pre>");
}

TEST(ServerRenderer, KeepsLeadingNewlineInTextareaAndListing) {
  EXPECT_EQ(render_to_string(element("textarea").child(text_node("\nline")).build()),
            "<textarea>\n\nline</textarea>");
  EXPECT_EQ(render_to_string(element("listing").child(text_node("\nline")).build()),
            "<listing>\n\nline</listing>");
}

TEST(ServerRenderer, ForeignNamespaceElementsAreNotTreatedAsVoid) {
  const Node tree = element("svg", "http://www.w3.org/2000/svg")
                        .attribute("viewBox", "0 0 10 10")
                        .child(element("path", "http://www.w3.org/2000/svg").attribute("d", "M0 0").build())
                        .build();
  EXPECT_EQ(render_to_string(tree), R"(<svg viewBox="0 0 10 10"><path d="M0 0"></path></svg>)");
}

TEST(ServerRenderer, AVoidTagNameInAForeignNamespaceGetsAClosingTag) {
  EXPECT_EQ(render_to_string(element("source", "http://www.w3.org/2000/svg").build()),
            "<source></source>");
  EXPECT_EQ(render_to_string(element("source").build()), "<source>");
}

TEST(ServerRenderer, EventHandlersAreNotPartOfTheMarkup) {
  const Node tree = element("button")
                        .attribute("type", "button")
                        .event("click", [] {})
                        .child(text_node("go"))
                        .build();
  EXPECT_EQ(render_to_string(tree), R"(<button type="button">go</button>)");
}

TEST(ServerRenderer, ReleasesContextValuesWhenTheRenderEnds) {
  const auto value = std::make_shared<int>(7);
  const Node tree = component_of([value] {
    provide_context<std::shared_ptr<int>>(ComponentScope::current(), value);
    return element("p").build();
  });
  const long owners_before = value.use_count();

  (void)render_to_string(tree);

  EXPECT_EQ(value.use_count(), owners_before);
}

TEST(ServerRenderer, RendersOnSeveralThreadsAtOnce) {
  const auto page = [] {
    return component_of([] {
      provide_context<int>(ComponentScope::current(), 5);
      return element("div")
          .child(component_of([] {
            const auto own = use_state<int>(3);
            return element("p")
                .child(text_node(std::to_string(own.get() + use_context<int>().value_or(0))))
                .build();
          }))
          .build();
    });
  };
  const std::string expected = render_to_string(page());
  ASSERT_EQ(expected, "<div><p>8</p></div>");
  std::atomic<int> mismatches{0};
  std::vector<std::thread> workers;
  for (int worker = 0; worker < 4; ++worker) {
    workers.emplace_back([&page, &expected, &mismatches] {
      for (int render = 0; render < 2000; ++render) {
        if (render_to_string(page()) != expected) {
          ++mismatches;
        }
      }
    });
  }
  for (std::thread& worker : workers) {
    worker.join();
  }

  EXPECT_EQ(mismatches.load(), 0);
}

TEST(ServerRenderer, JoinsAdjacentTextInElementsThatCannotHoldComments) {
  for (const std::string tag : {"textarea", "title", "style", "script"}) {
    const Node tree = element(tag).child(text_node("a")).child(text_node("b")).build();
    EXPECT_EQ(render_to_string(tree), "<" + tag + ">ab</" + tag + ">");
  }
}

TEST(ServerRenderer, ScriptTextCannotCloseItsElement) {
  EXPECT_EQ(render_to_string(element("script").child(text_node("a</SCRIPT><b>")).build()),
            R"(<script>a<\/SCRIPT><b></script>)");
  EXPECT_EQ(render_to_string(
                element("script").child(text_node("a</scr")).child(text_node("ipt>")).build()),
            R"(<script>a<\/script></script>)");
  EXPECT_EQ(render_to_string(element("script").child(text_node("x = '<!--';")).build()),
            R"(<script>x = '<\u0021--';</script>)");
}

TEST(ServerRenderer, StyleTextCannotCloseItsElement) {
  EXPECT_EQ(render_to_string(element("style").child(text_node("a</style><b>")).build()),
            R"(<style>a<\/style><b></style>)");
}

TEST(ServerRenderer, TextFromAComponentInsideRawTextIsNotEntityEncoded) {
  const Node tree = element("style")
                        .child(component_of([] { return text_node("a > b"); }))
                        .build();
  EXPECT_EQ(render_to_string(tree), "<style>a > b</style>");
}

TEST(ServerRenderer, DropsNamesThatWouldWriteMarkupOfTheirOwn) {
  const Node tree = element("div")
                        .attribute("x onmouseover=alert(1)", "y")
                        .attribute("a><script", "y")
                        .attribute("data-ok", "1")
                        .build();
  EXPECT_EQ(render_to_string(tree), R"(<div data-ok="1"></div>)");
  EXPECT_EQ(render_to_string(element("div onload=x").child(text_node("t")).build()), "");
}

TEST(ServerRenderer, AComponentsElementInsideSvgIsNotVoid) {
  const Node tree = element("svg", "http://www.w3.org/2000/svg")
                        .child(component_of([] { return element("source").build(); }))
                        .build();
  EXPECT_EQ(render_to_string(tree), "<svg><source></source></svg>");
}

TEST(ServerRenderer, AnSvgTagWithoutANamespaceIsStillSvgToTheParser) {
  const Node tree =
      element("svg").child(element("style").child(text_node("a<b>")).build()).build();
  EXPECT_EQ(render_to_string(tree), "<svg><style>a&lt;b&gt;</style></svg>");
}

TEST(ServerRenderer, WritesATextareaValueAsItsContent) {
  EXPECT_EQ(render_to_string(element("textarea").attribute("value", "a<b").build()),
            "<textarea>a&lt;b</textarea>");
}

TEST(ServerRenderer, WritesNoBoundaryMarkersWhereTheyWouldBeText) {
  const Node tree = element("title")
                        .child(suspense(element("i").build(), {text_node("Hello")}))
                        .build();
  EXPECT_EQ(render_to_string(tree), "<title>Hello</title>");
}

TEST(ServerRenderer, AVoidElementEndsTheNewlineGuard) {
  const Node tree = element("pre").child(element("br").build()).child(text_node("\ntail")).build();
  EXPECT_EQ(render_to_string(tree), "<pre><br>\ntail</pre>");
}

// The parser ignores case in tag names, and inside svg everything is
// svg, whatever namespace the app gave it.
TEST(ServerRenderer, DecidesRawTextAsTheParserWill) {
  EXPECT_EQ(render_to_string(
                element("SVG").child(element("style").child(text_node("a<b>")).build()).build()),
            "<SVG><style>a&lt;b&gt;</style></SVG>");
  EXPECT_EQ(render_to_string(element("svg")
                                 .child(element("style", "http://www.w3.org/1999/xhtml")
                                            .child(text_node("</svg><img>"))
                                            .build())
                                 .build()),
            "<svg><style>&lt;/svg&gt;&lt;img&gt;</style></svg>");
}

TEST(ServerRenderer, SuspendingOutsideEveryBoundaryIsReported) {
  std::vector<std::string> reports;
  set_failure_callback([&reports](const Failure& failure) { reports.push_back(failure.message); });
  const PendingWork pending_work;

  (void)render_to_string(component_of([pending_work] { return suspend(pending_work); }));

  set_failure_callback([](const Failure&) {});
  ASSERT_EQ(reports.size(), 1);
  EXPECT_NE(reports.front().find("boundary"), std::string::npos) << reports.front();
}

// Only svg's foreignObject goes back to HTML, and an svg tag opens svg
// content whatever namespace the app gave it.
TEST(ServerRenderer, EscapesStyleTextWhereverTheParserSeesForeignContent) {
  const Node style = element("style").child(text_node("<img>")).build();
  EXPECT_EQ(render_to_string(
                element("math").child(element("foreignObject").child(style).build()).build()),
            "<math><foreignObject><style>&lt;img&gt;</style></foreignObject></math>");
  EXPECT_EQ(render_to_string(
                element("svg", "http://www.w3.org/1999/xhtml").child(style).build()),
            "<svg><style>&lt;img&gt;</style></svg>");
}

TEST(ServerRenderer, ProvideValueReachesDescendantComponent) {
  const Node tree = element("div")
                        .child(provide_value<std::string>(
                            "themed", {component_of([] {
                              const auto theme = use_context<std::string>();
                              return text_node(theme.value_or("none"));
                            })}))
                        .build();
  EXPECT_EQ(render_to_string(tree), "<div>themed</div>");
}

TEST(ServerRenderer, NearestProvideValueWins) {
  const Node tree = provide_value<std::string>(
      "outer", {provide_value<std::string>("inner", {component_of([] {
        return text_node(use_context<std::string>().value_or("none"));
      })})});
  EXPECT_EQ(render_to_string(tree), "inner");
}

TEST(ServerRenderer, ComponentProviderNearerThanEnclosingProvideValue) {
  const Node tree = provide_value<std::string>(
      "markup", {component_of([] {
        provide_context<std::string>(ComponentScope::current(), std::string{"component"});
        return component_of([] {
          return text_node(use_context<std::string>().value_or("none"));
        });
      })});
  EXPECT_EQ(render_to_string(tree), "component");
}

TEST(ServerRenderer, ProvideValueDoesNotLeakToSibling) {
  const Node tree = element("div")
                        .child(element("p")
                                   .child(provide_value<std::string>(
                                       "dark", {component_of([] {
                                         return text_node(
                                             use_context<std::string>().value_or("none"));
                                       })}))
                                   .build())
                        .child(element("p")
                                   .child(component_of([] {
                                     return text_node(
                                         use_context<std::string>().value_or("none"));
                                   }))
                                   .build())
                        .build();
  EXPECT_EQ(render_to_string(tree), "<div><p>dark</p><p>none</p></div>");
}
