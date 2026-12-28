// Reconciler placement: components, fragments and contexts nested
// inside elements, in-place replacement, keyed moves, portals, and
// the component runtime wiring that depends on a nested position
// (own re-render, props, context, cleanup).
#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <string>

#include "mounted.hpp"
#include "node_factories.hpp"
#include "fake_dom.hpp"
#include "graft/builder.hpp"
#include "graft/reconciler.hpp"
#include "graft/component.hpp"
#include "graft/context.hpp"
#include "graft/hooks.hpp"
#include "graft/render.hpp"
#include "graft/state.hpp"
#include "queued_flush_strategy.hpp"

using namespace graft;
using graft::test::fragment_of;
using graft::test::Mounted;
using graft::test::FakeDom;
using graft::test::QueuedFlushStrategy;

namespace {

Node keyed_item(std::string key_text, std::string label) {
  return element("li").key(key_text).child(text_node(label)).build();
}

}  // namespace

TEST(Reconciler, ComponentNestedInElementMounts) {
  Mounted mounted{element("div")
                      .child(component_of(
                          [] { return element("span").child(text_node("hi")).build(); }))
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><div><span>'hi'</span></div></main>");
}

TEST(Reconciler, FragmentNestedInElementMounts) {
  Mounted mounted{
      element("div").child(fragment_of({text_node("a"), text_node("b")})).child(text_node("c")).build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><div>'a''b''c'</div></main>");
}

TEST(Reconciler, ContextNestedInElementMounts) {
  Mounted mounted{element("div")
                      .child(provide_value<int>(5, {text_node("a"), text_node("b")}))
                      .child(text_node("c"))
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><div>'a''b''c'</div></main>");
}

TEST(Reconciler, TextUpdateKeepsSiblingOrder) {
  auto tree = [](std::string label) {
    return element("div").child(text_node(label)).child(element("span").build()).build();
  };
  Mounted mounted{tree("a")};
  ASSERT_TRUE(mounted.mount_result.has_value());
  ASSERT_TRUE(mounted.reconciler.update(tree("b")).has_value());
  EXPECT_EQ(mounted.html(), "<main><div>'b'<span></span></div></main>");
}

TEST(Reconciler, TagChangeReplacesInPlace) {
  auto tree = [](std::string middle_tag) {
    return element("div")
        .child(element("span").build())
        .child(element(middle_tag).build())
        .child(element("em").build())
        .build();
  };
  Mounted mounted{tree("p")};
  ASSERT_TRUE(mounted.mount_result.has_value());
  ASSERT_TRUE(mounted.reconciler.update(tree("section")).has_value());
  EXPECT_EQ(mounted.html(), "<main><div><span></span><section></section><em></em></div></main>");
}

TEST(Reconciler, KindChangeReplacesInPlace) {
  auto tree = [](bool as_text) {
    return element("div")
        .child(as_text ? text_node("x") : element("b").build())
        .child(element("i").build())
        .build();
  };
  Mounted mounted{tree(true)};
  ASSERT_TRUE(mounted.mount_result.has_value());
  ASSERT_TRUE(mounted.reconciler.update(tree(false)).has_value());
  EXPECT_EQ(mounted.html(), "<main><div><b></b><i></i></div></main>");
  ASSERT_TRUE(mounted.reconciler.update(tree(true)).has_value());
  EXPECT_EQ(mounted.html(), "<main><div>'x'<i></i></div></main>");
}

TEST(Reconciler, FragmentGrowthInsertsBeforeTrailingSibling) {
  auto tree = [](std::vector<Node> items) {
    return element("div").child(fragment_of(std::move(items))).child(element("p").build()).build();
  };
  Mounted mounted{tree({text_node("a")})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  ASSERT_TRUE(mounted.reconciler.update(tree({text_node("a"), text_node("b")})).has_value());
  EXPECT_EQ(mounted.html(), "<main><div>'a''b'<p></p></div></main>");
}

TEST(Reconciler, EmptyFragmentGrowsInPlace) {
  auto tree = [](std::vector<Node> items) {
    return element("div").child(fragment_of(std::move(items))).child(element("p").build()).build();
  };
  Mounted mounted{tree({})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><div><p></p></div></main>");
  ASSERT_TRUE(mounted.reconciler.update(tree({text_node("x")})).has_value());
  EXPECT_EQ(mounted.html(), "<main><div>'x'<p></p></div></main>");
  ASSERT_TRUE(mounted.reconciler.update(tree({})).has_value());
  EXPECT_EQ(mounted.html(), "<main><div><p></p></div></main>");
}

TEST(Reconciler, KeyedReorderKeepsTrailingSibling) {
  auto tree = [](std::vector<Node> items) {
    return element("div").child(fragment_of(std::move(items))).child(element("p").build()).build();
  };
  Mounted mounted{tree({keyed_item("a", "A"), keyed_item("b", "B")})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  ASSERT_TRUE(
      mounted.reconciler.update(tree({keyed_item("b", "B"), keyed_item("a", "A"), keyed_item("c", "C")}))
          .has_value());
  EXPECT_EQ(mounted.html(),
            "<main><div><li>'B'</li><li>'A'</li><li>'C'</li><p></p></div></main>");
}

TEST(Reconciler, KeyedReorderMovesExistingElements) {
  Mounted mounted{element("ul")
                      .child(fragment_of({keyed_item("a", "A"), keyed_item("b", "B")}))
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  const DomNodeId list_id = mounted.dom.find_node(mounted.parent)->child_ids.front();
  const DomNodeId first_before = mounted.dom.find_node(list_id)->child_ids.front();
  ASSERT_TRUE(mounted.reconciler.update(element("ul")
                                        .child(fragment_of({keyed_item("b", "B"), keyed_item("a", "A")}))
                                        .build())
                  .has_value());
  // Reordering keeps the same DOM nodes: the old first item is now last.
  EXPECT_EQ(mounted.dom.find_node(list_id)->child_ids.back(), first_before);
}

TEST(Reconciler, KeyedReorderMovesOnlyThePositionsOutOfOrder) {
  auto list = [](std::vector<std::string> keys) {
    std::vector<Node> items;
    for (const std::string& key_text : keys) {
      items.push_back(keyed_item(key_text, key_text));
    }
    return element("ul").child(fragment_of(std::move(items))).build();
  };
  Mounted mounted{list({"a", "b", "c", "d"})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  const DomNodeId list_id = mounted.dom.find_node(mounted.parent)->child_ids.front();
  const std::vector<DomNodeId> before = mounted.dom.find_node(list_id)->child_ids;

  // The first item goes to the end: it is the only one that moves.
  mounted.dom.clear_placements();
  ASSERT_TRUE(mounted.reconciler.update(list({"b", "c", "d", "a"})).has_value());
  EXPECT_EQ(mounted.dom.placements(), std::vector<DomNodeId>{before[0]});

  // The last item goes to the front: again only that one moves.
  mounted.dom.clear_placements();
  ASSERT_TRUE(mounted.reconciler.update(list({"a", "b", "c", "d"})).has_value());
  EXPECT_EQ(mounted.dom.placements(), std::vector<DomNodeId>{before[0]});
  EXPECT_EQ(mounted.dom.find_node(list_id)->child_ids, before);
}

TEST(Reconciler, FragmentRootRemovalDetachesEveryChild) {
  Mounted mounted{fragment_of({text_node("a"), element("b").build()})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main>'a'<b></b></main>");
  ASSERT_TRUE(mounted.reconciler.remove().has_value());
  EXPECT_EQ(mounted.html(), "<main></main>");
}

TEST(Reconciler, PortalContentStaysInItsHost) {
  FakeDom dom;
  const DomNodeId parent = *dom.create_element("main", std::nullopt);
  const DomNodeId host = *dom.create_element("section", std::nullopt);
  Reconciler reconciler{dom};
  ASSERT_TRUE(reconciler
                  .mount(element("div")
                             .child(text_node("local"))
                             .child(portal(text_node("away"), host))
                             .child(text_node("after"))
                             .build(),
                         parent)
                  .has_value());
  EXPECT_EQ(dom.describe(parent), "<main><div>'local''after'</div></main>");
  EXPECT_EQ(dom.describe(host), "<section>'away'</section>");
  ASSERT_TRUE(reconciler.remove().has_value());
  EXPECT_EQ(dom.describe(host), "<section></section>");
}

TEST(Reconciler, PortalInsertsBeforeInnerSibling) {
  FakeDom dom;
  const DomNodeId parent = *dom.create_element("main", std::nullopt);
  const DomNodeId host = *dom.create_element("section", std::nullopt);
  const DomNodeId existing = *dom.create_element("span", std::nullopt);
  ASSERT_TRUE(dom.append_child(host, existing).has_value());
  Reconciler reconciler{dom};
  ASSERT_TRUE(reconciler.mount(portal(text_node("first"), host, existing), parent).has_value());
  EXPECT_EQ(dom.describe(host), "<section>'first'<span></span></section>");
}

TEST(Reconciler, PortalUpdatesKeepTheirPlaceAmongSiblings) {
  FakeDom dom;
  const DomNodeId parent = *dom.create_element("main", std::nullopt);
  const DomNodeId host = *dom.create_element("section", std::nullopt);
  const DomNodeId existing = *dom.create_element("span", std::nullopt);
  ASSERT_TRUE(dom.append_child(host, existing).has_value());
  Reconciler reconciler{dom};
  auto tree = [host, existing](Node away) {
    return element("div")
        .child(text_node("local"))
        .child(portal(std::move(away), host, existing))
        .child(text_node("after"))
        .build();
  };
  ASSERT_TRUE(reconciler.mount(tree(text_node("away")), parent).has_value());
  EXPECT_EQ(dom.describe(host), "<section>'away'<span></span></section>");

  ASSERT_TRUE(reconciler.update(tree(text_node("gone"))).has_value());
  EXPECT_EQ(dom.describe(host), "<section>'gone'<span></span></section>");

  ASSERT_TRUE(reconciler.update(tree(element("b").build())).has_value());
  EXPECT_EQ(dom.describe(host), "<section><b></b><span></span></section>");
  EXPECT_EQ(dom.describe(parent), "<main><div>'local''after'</div></main>");
  EXPECT_TRUE(dom.rejected_calls().empty());
}

TEST(Reconciler, NestedComponentRerendersItsOwnDom) {
  QueuedFlushStrategy queued;
  State<int> count_handle;
  Mounted mounted{
      element("div")
          .child(component_of([&count_handle] {
            count_handle = use_state<int>(0);
            return element("span").child(text_node(std::to_string(count_handle.get()))).build();
          }))
          .child(element("p").build())
          .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><div><span>'0'</span><p></p></div></main>");

  count_handle.set(4);
  queued.run_pending();
  EXPECT_EQ(mounted.html(), "<main><div><span>'4'</span><p></p></div></main>");
}

TEST(Reconciler, ParentRerenderPassesNewPropsToNestedComponent) {
  auto tree = [](std::string label) {
    return element("div")
        .child(component_of([label] { return element("span").child(text_node(label)).build(); }))
        .build();
  };
  Mounted mounted{tree("old")};
  ASSERT_TRUE(mounted.mount_result.has_value());
  ASSERT_TRUE(mounted.reconciler.update(tree("new")).has_value());
  EXPECT_EQ(mounted.html(), "<main><div><span>'new'</span></div></main>");
}

TEST(Reconciler, NestedComponentStateSurvivesParentRerender) {
  State<int> count_handle;
  auto tree = [&count_handle](std::string label) {
    return element("div")
        .child(component_of([&count_handle, label] {
          count_handle = use_state<int>(10);
          return element("span")
              .child(text_node(label + std::to_string(count_handle.get())))
              .build();
        }))
        .build();
  };
  Mounted mounted{tree("a")};
  ASSERT_TRUE(mounted.mount_result.has_value());
  count_handle.set(11);
  ASSERT_TRUE(mounted.reconciler.update(tree("b")).has_value());
  EXPECT_EQ(mounted.html(), "<main><div><span>'b11'</span></div></main>");
}

TEST(Reconciler, ConsumerReadsProviderAcrossMountedComponents) {
  std::optional<int> seen;
  Mounted mounted{component_of([&seen] {
    provide_context<int>(ComponentScope::current(), 7);
    return element("div")
        .child(component_of([&seen] {
          seen = use_context<int>();
          return text_node("consumer");
        }))
        .build();
  })};
  ASSERT_TRUE(mounted.mount_result.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, 7);
}

// ---- Context in markup -------------------------------------------------

TEST(Reconciler, ProvideValueReachesMountedDescendant) {
  std::optional<std::string> seen;
  Mounted mounted{element("div")
                      .child(provide_value<std::string>(
                          "dark", {component_of([&seen] {
                            seen = use_context<std::string>();
                            return text_node("themed");
                          })}))
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, "dark");
  EXPECT_EQ(mounted.html(), "<main><div>'themed'</div></main>");
}

TEST(Reconciler, NearestProvideValueWins) {
  std::optional<std::string> seen;
  Mounted mounted{provide_value<std::string>(
      "outer", {provide_value<std::string>(
                    "inner", {component_of([&seen] {
                      seen = use_context<std::string>();
                      return text_node("seen");
                    })})})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, "inner");
  EXPECT_EQ(mounted.html(), "<main>'seen'</main>");
}

TEST(Reconciler, ComponentProviderNearerThanEnclosingProvideValue) {
  std::optional<std::string> seen;
  Mounted mounted{provide_value<std::string>(
      "markup", {component_of([&seen] {
        provide_context<std::string>(ComponentScope::current(), std::string{"component"});
        return component_of([&seen] {
          seen = use_context<std::string>();
          return text_node("seen");
        });
      })})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, "component");
  EXPECT_EQ(mounted.html(), "<main>'seen'</main>");
}

TEST(Reconciler, EnclosingProvideValueNearerThanParentComponentProvider) {
  std::optional<std::string> seen;
  Mounted mounted{component_of([&seen] {
    provide_context<std::string>(ComponentScope::current(), std::string{"component"});
    return provide_value<std::string>("markup", {component_of([&seen] {
      seen = use_context<std::string>();
      return text_node("seen");
    })});
  })};
  ASSERT_TRUE(mounted.mount_result.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, "markup");
  EXPECT_EQ(mounted.html(), "<main>'seen'</main>");
}

TEST(Reconciler, ProvideValueChangeReachesMountedConsumer) {
  std::optional<int> seen;
  auto tree = [&seen](int value) {
    return provide_value<int>(
        value, {element("span")
                    .child(component_of([&seen] {
                      seen = use_context<int>();
                      return text_node(std::to_string(seen.value_or(-1)));
                    }))
                    .build()});
  };
  Mounted mounted{tree(1)};
  ASSERT_TRUE(mounted.mount_result.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, 1);
  EXPECT_EQ(mounted.html(), "<main><span>'1'</span></main>");
  seen.reset();
  ASSERT_TRUE(mounted.reconciler.update(tree(2)).has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, 2);
  EXPECT_EQ(mounted.html(), "<main><span>'2'</span></main>");
}

TEST(Reconciler, RemovingTreeRunsNestedEffectCleanups) {
  int cleanups{0};
  Mounted mounted{element("div")
                      .child(component_of([&cleanups] {
                        use_effect(
                            [&cleanups]() -> EffectBody {
                              return EffectBody{.cleanup = [&cleanups] { ++cleanups; }};
                            },
                            no_dependencies());
                        return text_node("x");
                      }))
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(cleanups, 0);
  ASSERT_TRUE(mounted.reconciler.remove().has_value());
  EXPECT_EQ(cleanups, 1);
}

TEST(Reconciler, RerenderQueuedForRemovedComponentIsDropped) {
  QueuedFlushStrategy queued;
  State<int> count_handle;
  int render_count{0};
  {
    Mounted mounted{element("div")
                        .child(component_of([&count_handle, &render_count] {
                          ++render_count;
                          count_handle = use_state<int>(0);
                          return text_node("x");
                        }))
                        .build()};
    ASSERT_TRUE(mounted.mount_result.has_value());
    count_handle.set(1);
    ASSERT_TRUE(mounted.reconciler.remove().has_value());
  }
  queued.run_pending();
  EXPECT_EQ(render_count, 1);
}

// ---- Namespaces -------------------------------------------------------

TEST(Reconciler, ElementNamespacesReachTheDom) {
  const std::string svg_namespace = "http://www.w3.org/2000/svg";
  Mounted mounted{element("div")
                      .child(element("svg", svg_namespace)
                                 .child(element("path", svg_namespace).build())
                                 .build())
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());

  const DomNodeId div = mounted.dom.find_node(mounted.parent)->child_ids.front();
  const DomNodeId svg = mounted.dom.find_node(div)->child_ids.front();
  const DomNodeId path = mounted.dom.find_node(svg)->child_ids.front();
  EXPECT_FALSE(mounted.dom.find_node(div)->namespace_uri.has_value());
  EXPECT_EQ(mounted.dom.find_node(svg)->namespace_uri, std::optional<std::string>{svg_namespace});
  EXPECT_EQ(mounted.dom.find_node(path)->namespace_uri, std::optional<std::string>{svg_namespace});
}

TEST(Reconciler, AComponentsElementInsideSvgJoinsItsNamespace) {
  const std::string svg_namespace = "http://www.w3.org/2000/svg";
  const Node circle = component_of([] { return element("circle").build(); });
  Mounted mounted{element("svg", svg_namespace)
                      .child(circle)
                      .child(element("foreignObject", svg_namespace)
                                 .child(component_of([] { return element("div").build(); }))
                                 .build())
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());

  const DomNodeId svg = mounted.dom.find_node(mounted.parent)->child_ids.front();
  const std::vector<DomNodeId> children = mounted.dom.find_node(svg)->child_ids;
  EXPECT_EQ(mounted.dom.find_node(children.at(0))->namespace_uri,
            std::optional<std::string>{svg_namespace});
  const DomNodeId inside_foreign = mounted.dom.find_node(children.at(1))->child_ids.front();
  EXPECT_FALSE(mounted.dom.find_node(inside_foreign)->namespace_uri.has_value());
}

TEST(Reconciler, SvgAndMathTagsGetTheirNamespaceWithoutBeingTold) {
  Mounted mounted{element("div")
                      .child(element("svg").child(element("circle").build()).build())
                      .child(element("math").build())
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());

  const DomNodeId div = mounted.dom.find_node(mounted.parent)->child_ids.front();
  const DomNodeId svg = mounted.dom.find_node(div)->child_ids.at(0);
  const DomNodeId math = mounted.dom.find_node(div)->child_ids.at(1);
  EXPECT_EQ(mounted.dom.find_node(svg)->namespace_uri,
            std::optional<std::string>{"http://www.w3.org/2000/svg"});
  EXPECT_EQ(mounted.dom.find_node(mounted.dom.find_node(svg)->child_ids.front())->namespace_uri,
            std::optional<std::string>{"http://www.w3.org/2000/svg"});
  EXPECT_EQ(mounted.dom.find_node(math)->namespace_uri,
            std::optional<std::string>{"http://www.w3.org/1998/Math/MathML"});
}

TEST(Reconciler, ChangingAnElementsNamespaceReplacesTheElement) {
  const std::string svg_namespace = "http://www.w3.org/2000/svg";
  Mounted mounted{element("a").build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  const DomNodeId plain = mounted.dom.find_node(mounted.parent)->child_ids.front();

  ASSERT_TRUE(mounted.reconciler.update(element("a", svg_namespace).build()).has_value());
  const DomNodeId namespaced = mounted.dom.find_node(mounted.parent)->child_ids.front();
  EXPECT_NE(namespaced, plain);
  EXPECT_EQ(mounted.dom.find_node(namespaced)->namespace_uri,
            std::optional<std::string>{svg_namespace});
}
