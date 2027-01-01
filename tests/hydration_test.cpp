// Hydration: a client tree adopts the DOM a server render produced
// instead of building new nodes, then behaves like any mounted app.
#include <gtest/gtest.h>

#include <stdexcept>

#include <memory>
#include <string>

#include "server_page.hpp"
#include "node_factories.hpp"
#include "fake_dom.hpp"
#include "graft/mounted_app.hpp"
#include "graft/builder.hpp"
#include "graft/reconciler.hpp"
#include "graft/component.hpp"
#include "graft/context.hpp"
#include "graft/hooks.hpp"
#include "graft/server_renderer.hpp"
#include "graft/state.hpp"
#include "markup_loader.hpp"
#include "queued_flush_strategy.hpp"

using namespace graft;
using graft::test::fragment_of;
using graft::test::ServerPage;
using graft::test::FakeDom;
using graft::test::QueuedFlushStrategy;

namespace {

}  // namespace

TEST(Hydration, AdoptsServerNodesInsteadOfCreatingNew) {
  const Node tree = element("div")
                        .attribute("class", "app")
                        .child(element("p").child(text_node("hello")).build())
                        .child(element("span").child(text_node("world")).build())
                        .build();
  ServerPage page{tree};
  const DomNodeId root_before = page.dom.find_node(page.host)->child_ids.front();

  ASSERT_TRUE(page.reconciler.hydrate(tree, page.host).has_value());
  EXPECT_EQ(page.dom.node_count(), page.nodes_before);
  EXPECT_EQ(page.dom.describe(page.host), page.html_before);
  EXPECT_EQ(page.dom.find_node(page.host)->child_ids.front(), root_before);
}

TEST(Hydration, AttachesEventHandlersToAdoptedElements) {
  int button_clicks{0};
  auto tree = [&button_clicks] {
    return element("div")
        .child(element("button")
                   .event("click", [&button_clicks] { ++button_clicks; })
                   .child(text_node("go"))
                   .build())
        .build();
  };
  ServerPage page{tree()};
  ASSERT_TRUE(page.reconciler.hydrate(tree(), page.host).has_value());

  const DomNodeId root = page.dom.find_node(page.host)->child_ids.front();
  const DomNodeId button = page.dom.find_node(root)->child_ids.front();
  page.dom.fire_browser_event(button, "click");
  EXPECT_EQ(button_clicks, 1);
}

TEST(Hydration, HydratedComponentRerendersIntoAdoptedDom) {
  QueuedFlushStrategy queued;
  State<int> count_handle;
  auto tree = [&count_handle] {
    return component_of([&count_handle] {
      count_handle = use_state<int>(0);
      return element("div")
          .child(element("p").child(text_node("count " + std::to_string(count_handle.get()))).build())
          .child(element("button").child(text_node("+")).build())
          .build();
    });
  };
  ServerPage page{tree()};
  ASSERT_TRUE(page.reconciler.hydrate(tree(), page.host).has_value());
  const DomNodeId root = page.dom.find_node(page.host)->child_ids.front();
  const DomNodeId button_before = page.dom.find_node(root)->child_ids.back();

  count_handle.set(3);
  queued.run_pending();

  EXPECT_EQ(page.dom.describe(page.host), "<main><div><p>'count 3'</p><button>'+'</button></div></main>");
  EXPECT_EQ(page.dom.find_node(root)->child_ids.back(), button_before);
}

TEST(Hydration, AdjacentTextNodesHydrateSeparately) {
  const Node tree = element("p").child(text_node("a")).child(text_node("b")).build();
  ServerPage page{tree};
  EXPECT_EQ(page.html_before, "<main><p>'a'<!---->'b'</p></main>");
  ASSERT_TRUE(page.reconciler.hydrate(tree, page.host).has_value());
  EXPECT_EQ(page.dom.node_count(), page.nodes_before);
}

TEST(Hydration, EmptyTextNodeIsInsertedInPlace) {
  const Node tree = element("p").child(text_node("")).child(element("span").build()).build();
  ServerPage page{tree};
  ASSERT_TRUE(page.reconciler.hydrate(tree, page.host).has_value());
  EXPECT_EQ(page.dom.describe(page.host), "<main><p>''<span></span></p></main>");
}

TEST(Hydration, FragmentRootAndNestedComponentsAreAdopted) {
  const Node tree = fragment_of({element("h1").child(text_node("title")).build(),
                                 component_of([] {
                                   return fragment_of({element("p").child(text_node("a")).build(),
                                                       element("p").child(text_node("b")).build()});
                                 })});
  ServerPage page{tree};
  ASSERT_TRUE(page.reconciler.hydrate(tree, page.host).has_value());
  EXPECT_EQ(page.dom.node_count(), page.nodes_before);
  EXPECT_EQ(page.dom.describe(page.host), page.html_before);
}

TEST(Hydration, ContextReachesHydratedDescendants) {
  std::optional<std::string> seen;
  auto tree = [&seen] {
    return component_of([&seen] {
      provide_context<std::string>(ComponentScope::current(), std::string{"dark"});
      return element("div")
          .child(component_of([&seen] {
            seen = use_context<std::string>();
            return text_node("themed");
          }))
          .build();
    });
  };
  ServerPage page{tree()};
  seen.reset();
  ASSERT_TRUE(page.reconciler.hydrate(tree(), page.host).has_value());
  EXPECT_EQ(seen.value_or("none"), "dark");
}

TEST(Hydration, TextContentMismatchIsRepaired) {
  ServerPage page{element("p").child(text_node("stale")).build()};
  ASSERT_TRUE(page.reconciler.hydrate(element("p").child(text_node("fresh")).build(), page.host).has_value());
  EXPECT_EQ(page.dom.describe(page.host), "<main><p>'fresh'</p></main>");
}

TEST(Hydration, PortalContentMountsIntoItsHostFresh) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  const DomNodeId portal_host = *dom.create_element("section", std::nullopt);
  auto tree = [portal_host] {
    return element("div").child(text_node("a")).child(portal(text_node("away"), portal_host)).build();
  };
  ASSERT_TRUE(graft::test::load_markup(dom, host, render_to_string(tree())));
  Reconciler reconciler{dom};
  ASSERT_TRUE(reconciler.hydrate(tree(), host).has_value());
  EXPECT_EQ(dom.describe(host), "<main><div>'a'</div></main>");
  EXPECT_EQ(dom.describe(portal_host), "<section>'away'</section>");
}

// The markup parser makes one text node of them, so they cannot be
// adopted one for one.
TEST(Hydration, AdjacentTextInATextareaHydrates) {
  const auto tree = [](std::string second) {
    return element("textarea").child(text_node("a")).child(text_node(second)).build();
  };
  ServerPage page{tree("b")};

  ASSERT_TRUE(page.reconciler.hydrate(tree("b"), page.host).has_value());

  EXPECT_EQ(page.dom.describe(page.host), "<main><textarea>'a''b'</textarea></main>");
  ASSERT_TRUE(page.reconciler.update(tree("c")).has_value());
  EXPECT_EQ(page.dom.describe(page.host), "<main><textarea>'a''c'</textarea></main>");
  EXPECT_TRUE(page.dom.rejected_calls().empty());
}

TEST(Hydration, ARenderThatThrowsLeavesTheHostAndPortalsEmpty) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  const DomNodeId aside = *dom.create_element("aside", std::nullopt);
  ASSERT_TRUE(graft::test::load_markup(dom, host, "<div><p></p></div>"));
  const Node throwing = component_of([]() -> Node { throw std::runtime_error{"cannot show"}; });
  Reconciler reconciler{dom};

  EXPECT_THROW((void)reconciler.hydrate(element("div")
                                        .child(element("p").build())
                                        .child(portal(element("b").build(), aside))
                                        .child(throwing)
                                        .build(),
                                    host),
               std::runtime_error);

  EXPECT_EQ(dom.describe(host), "<main></main>");
  EXPECT_EQ(dom.describe(aside), "<aside></aside>");
}

TEST(Hydration, RemovingAHydratedAppTakesItsMarkerCommentsToo) {
  const Node tree = fragment_of({text_node("a"), text_node("b")});
  ServerPage page{tree};
  ASSERT_TRUE(page.reconciler.hydrate(tree, page.host).has_value());

  ASSERT_TRUE(page.reconciler.remove().has_value());

  EXPECT_EQ(page.dom.describe(page.host), "<main></main>");
}

TEST(Hydration, ATextareaValueHydratesFromItsContent) {
  const Node tree = element("textarea").attribute("value", "typed").build();
  ServerPage page{tree};

  ASSERT_TRUE(page.reconciler.hydrate(tree, page.host).has_value());

  EXPECT_TRUE(page.dom.rejected_calls().empty());
}

TEST(Hydration, LeftoverServerNodesAtTheTopFailHydration) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  ASSERT_TRUE(graft::test::load_markup(dom, host, "<p></p><p></p>"));
  Reconciler reconciler{dom};

  const auto result = reconciler.hydrate(element("p").build(), host);

  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(dom.describe(host), "<main></main>");
}

TEST(Hydration, TagMismatchFailsAndLeavesTheHostEmpty) {
  ServerPage page{element("div").child(text_node("x")).build()};
  auto result = page.reconciler.hydrate(element("section").child(text_node("x")).build(), page.host);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(page.dom.describe(page.host), "<main></main>");
  EXPECT_TRUE(page.dom.rejected_calls().empty());
}

TEST(Hydration, MismatchInsideAComponentCleansUpWithoutInvalidDomCalls) {
  auto tree = [](std::string tag) {
    return component_of([tag] { return element(tag).child(text_node("x")).build(); });
  };
  ServerPage page{tree("div")};
  auto result = page.reconciler.hydrate(tree("section"), page.host);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(page.dom.describe(page.host), "<main></main>");
  EXPECT_TRUE(page.dom.rejected_calls().empty());
}

TEST(Hydration, ExtraServerNodesFailHydration) {
  ServerPage page{element("div").child(element("p").build()).child(element("p").build()).build()};
  auto result = page.reconciler.hydrate(element("div").child(element("p").build()).build(), page.host);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(page.dom.describe(page.host), "<main></main>");
  EXPECT_TRUE(page.dom.rejected_calls().empty());
}

TEST(Hydration, MissingServerNodesFailHydration) {
  ServerPage page{element("div").child(element("p").build()).build()};
  auto result = page.reconciler.hydrate(
      element("div").child(element("p").build()).child(element("p").build()).build(), page.host);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(page.dom.describe(page.host), "<main></main>");
  EXPECT_TRUE(page.dom.rejected_calls().empty());
}

TEST(Hydration, ElementWhereServerRenderedTextFails) {
  ServerPage page{element("div").child(text_node("plain")).build()};
  auto result = page.reconciler.hydrate(element("div").child(element("b").build()).build(), page.host);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(page.dom.describe(page.host), "<main></main>");
  EXPECT_TRUE(page.dom.rejected_calls().empty());
}

TEST(Hydration, SvgTreeHydratesByLocalName) {
  const std::string svg_namespace = "http://www.w3.org/2000/svg";
  const Node tree = element("svg", svg_namespace)
                        .attribute("viewBox", "0 0 4 4")
                        .child(element("linearGradient", svg_namespace).build())
                        .build();
  ServerPage page{tree};
  ASSERT_TRUE(page.reconciler.hydrate(tree, page.host).has_value());
  EXPECT_EQ(page.dom.node_count(), page.nodes_before);
}

TEST(Hydration, MountedAppHydratesAndDestroysCleanly) {
  const Node tree = element("div").child(text_node("a")).child(text_node("b")).build();
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  ASSERT_TRUE(graft::test::load_markup(dom, host, render_to_string(tree)));
  const std::size_t nodes_before = dom.node_count();

  auto app = MountedApp::hydrate(dom, tree, host);
  ASSERT_TRUE(app.has_value());
  EXPECT_EQ(dom.node_count(), nodes_before);
  ASSERT_TRUE(app->update(element("div").child(text_node("a")).child(text_node("c")).build()).has_value());
  EXPECT_EQ(dom.describe(host), "<main><div>'a'<!---->'c'</div></main>");

  ASSERT_TRUE(app->unmount().has_value());
  EXPECT_EQ(dom.describe(host), "<main></main>");
}

TEST(Hydration, ProvideValueReachesHydratedDescendants) {
  std::optional<std::string> seen;
  auto tree = [&seen] {
    return provide_value<std::string>(
        "outer", {provide_value<std::string>(
                      "inner", {component_of([&seen] {
                        seen = use_context<std::string>();
                        return text_node(seen.value_or("none"));
                      })})});
  };
  EXPECT_EQ(render_to_string(tree()), "inner");
  ServerPage page{tree()};
  seen.reset();
  ASSERT_TRUE(page.reconciler.hydrate(tree(), page.host).has_value());
  EXPECT_EQ(seen.value_or("none"), "inner");
  EXPECT_EQ(page.dom.node_count(), page.nodes_before);
  EXPECT_EQ(page.dom.describe(page.host), page.html_before);
}
