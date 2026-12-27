// Suspense: the pending work primitive, the boundary that shows a
// fallback while components below it wait, and its server render and
// hydration.
#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "server_page.hpp"
#include "mounted.hpp"
#include "node_factories.hpp"
#include "fake_dom.hpp"
#include "graft/builder.hpp"
#include "graft/reconciler.hpp"
#include "graft/component.hpp"
#include "graft/hooks.hpp"
#include "graft/render.hpp"
#include "graft/server_renderer.hpp"
#include "graft/state.hpp"
#include "graft/suspense.hpp"
#include "markup_loader.hpp"
#include "queued_flush_strategy.hpp"

using namespace graft;
using graft::test::fragment_of;
using graft::test::Mounted;
using graft::test::ServerPage;
using graft::test::FakeDom;
using graft::test::QueuedFlushStrategy;

namespace {

Node label(std::string tag, std::string text) {
  return element(tag).child(text_node(text)).build();
}

// One piece of pending work, shared with the components waiting on it.
struct Gate {
  void open() { pending_work->complete(); }

  std::shared_ptr<PendingWork> pending_work{std::make_shared<PendingWork>()};
};

// A component that waits on the gate, then renders <p>text</p>.
Node waits_on(std::shared_ptr<PendingWork> pending_work, std::string text) {
  return component_of([pending_work, text] {
    if (!pending_work->is_complete()) {
      return suspend(*pending_work);
    }
    return label("p", text);
  });
}

}  // namespace

// ---- PendingWork -------------------------------------------------------

TEST(PendingWork, StaysPendingUntilCompleted) {
  const PendingWork pending_work;
  EXPECT_FALSE(pending_work.is_complete());
  pending_work.complete();
  EXPECT_TRUE(pending_work.is_complete());
}

TEST(PendingWork, ListenersRunOnceWhenItCompletes) {
  const PendingWork pending_work;
  int calls = 0;
  pending_work.on_complete([&calls] { ++calls; });
  pending_work.on_complete([&calls] { ++calls; });
  EXPECT_EQ(calls, 0);
  pending_work.complete();
  pending_work.complete();
  EXPECT_EQ(calls, 2);
}

TEST(PendingWork, ListeningAfterCompletionRunsImmediately) {
  const PendingWork pending_work;
  pending_work.complete();
  int calls = 0;
  pending_work.on_complete([&calls] { ++calls; });
  EXPECT_EQ(calls, 1);
}

TEST(PendingWork, CopiesShareIdentityAndState) {
  const PendingWork first;
  const PendingWork second;
  const PendingWork copy = first;
  EXPECT_EQ(copy, first);
  EXPECT_NE(first, second);
  first.complete();
  EXPECT_TRUE(copy.is_complete());
  EXPECT_FALSE(second.is_complete());
}

// ---- Boundary ---------------------------------------------------------

TEST(Suspense, ShowsChildrenWhenNothingSuspends) {
  Mounted mounted{element("div")
                      .child(suspense(label("i", "loading"), {label("p", "ready")}))
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><div><p>'ready'</p></div></main>");
}

TEST(Suspense, ShowsTheFallbackWhileAComponentIsSuspended) {
  Gate gate;
  Mounted mounted{suspense(label("i", "loading"), {waits_on(gate.pending_work, "ready")})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><i>'loading'</i></main>");
}

TEST(Suspense, CompletionShowsTheChildrenInPlace) {
  Gate gate;
  Mounted mounted{fragment_of({label("b", "before"),
                               suspense(label("i", "loading"),
                                        {label("u", "one"), waits_on(gate.pending_work, "ready")}),
                               label("b", "after")})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><b>'before'</b><i>'loading'</i><b>'after'</b></main>");

  gate.open();
  EXPECT_EQ(mounted.html(),
            "<main><b>'before'</b><u>'one'</u><p>'ready'</p><b>'after'</b></main>");
  EXPECT_TRUE(mounted.dom.rejected_calls().empty());
}

TEST(Suspense, FallbackStaysUntilAllPendingWorkCompletes) {
  Gate first;
  Gate second;
  Mounted mounted{suspense(label("i", "loading"), {waits_on(first.pending_work, "one"),
                                                   waits_on(second.pending_work, "two")})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><i>'loading'</i></main>");

  first.open();
  EXPECT_EQ(mounted.html(), "<main><i>'loading'</i></main>");

  second.open();
  EXPECT_EQ(mounted.html(), "<main><p>'one'</p><p>'two'</p></main>");
}

TEST(Suspense, CompletionIsDeferredToTheScheduler) {
  QueuedFlushStrategy queued;
  {
    Gate gate;
    Mounted mounted{suspense(label("i", "loading"), {waits_on(gate.pending_work, "ready")})};
    ASSERT_TRUE(mounted.mount_result.has_value());

    gate.open();
    EXPECT_EQ(mounted.html(), "<main><i>'loading'</i></main>");
    queued.run_pending();
    EXPECT_EQ(mounted.html(), "<main><p>'ready'</p></main>");
  }
}

TEST(Suspense, ARenderThatSuspendsLaterMovesTheContentOutAndBack) {
  auto gate = std::make_shared<std::optional<Gate>>();
  std::function<void()> refresh;
  int render_count = 0;
  Mounted mounted{fragment_of(
      {label("b", "before"),
       suspense(label("i", "loading"),
                {component_of([gate, &refresh, &render_count] {
                  refresh = use_rerender();
                  ++render_count;
                  if (gate->has_value() && !(*gate)->pending_work->is_complete()) {
                    return suspend(*(*gate)->pending_work);
                  }
                  return label("p", "ready " + std::to_string(render_count));
                })}),
       label("b", "after")})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><b>'before'</b><p>'ready 1'</p><b>'after'</b></main>");
  const DomNodeId paragraph_before = mounted.dom.find_node(mounted.parent)->child_ids.at(1);

  gate->emplace();
  refresh();
  EXPECT_EQ(mounted.html(), "<main><b>'before'</b><i>'loading'</i><b>'after'</b></main>");

  (*gate)->open();
  EXPECT_EQ(mounted.html(), "<main><b>'before'</b><p>'ready 3'</p><b>'after'</b></main>");
  // The content was kept mounted while it waited: same element.
  EXPECT_EQ(mounted.dom.find_node(mounted.parent)->child_ids.at(1), paragraph_before);
  EXPECT_TRUE(mounted.dom.rejected_calls().empty());
}

TEST(Suspense, ASuspendedRerenderKeepsThePreviousOutputUntilComplete) {
  auto gate = std::make_shared<std::optional<Gate>>();
  std::function<void()> refresh;
  int render_count = 0;
  Mounted mounted{suspense(
      label("i", "loading"), {component_of([gate, &refresh, &render_count] {
                                refresh = use_rerender();
                                ++render_count;
                                if (render_count == 2) {
                                  gate->emplace();
                                }
                                if (gate->has_value() && !(*gate)->pending_work->is_complete()) {
                                  return suspend(*(*gate)->pending_work);
                                }
                                return label("p", "render " + std::to_string(render_count));
                              })})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><p>'render 1'</p></main>");

  refresh();
  EXPECT_EQ(mounted.html(), "<main><i>'loading'</i></main>");

  (*gate)->open();
  EXPECT_EQ(mounted.html(), "<main><p>'render 3'</p></main>");
}

TEST(Suspense, ARenderThatStopsSuspendingReleasesTheBoundaryWithoutCompletion) {
  auto gate = std::make_shared<std::optional<Gate>>();
  gate->emplace();
  std::function<void()> refresh;
  Mounted mounted{suspense(label("i", "loading"),
                           {component_of([gate, &refresh] {
                             refresh = use_rerender();
                             if (gate->has_value()) {
                               return suspend(*(*gate)->pending_work);
                             }
                             return label("p", "ready");
                           })})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><i>'loading'</i></main>");

  const std::shared_ptr<PendingWork> still_pending = (*gate)->pending_work;
  gate->reset();
  refresh();
  EXPECT_FALSE(still_pending->is_complete());
  EXPECT_EQ(mounted.html(), "<main><p>'ready'</p></main>");
}

TEST(Suspense, SuspendedRendersDoNotRunEffects) {
  Gate gate;
  int effect_runs = 0;
  const std::shared_ptr<PendingWork> pending_work = gate.pending_work;
  Mounted mounted{suspense(
      label("i", "loading"), {component_of([pending_work, &effect_runs] {
                                use_effect(
                                    [&effect_runs] -> EffectBody {
                                      return EffectBody{.run = [&effect_runs] { ++effect_runs; }};
                                    },
                                    no_dependencies());
                                if (!pending_work->is_complete()) {
                                  return suspend(*pending_work);
                                }
                                return label("p", "ready");
                              })})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(effect_runs, 0);

  gate.open();
  EXPECT_EQ(effect_runs, 1);
}

TEST(Suspense, UpdatingTheRootWhileSuspendedReconcilesBothSides) {
  Gate gate;
  Mounted mounted{suspense(label("i", "loading"), {waits_on(gate.pending_work, "one")})};
  ASSERT_TRUE(mounted.mount_result.has_value());

  ASSERT_TRUE(mounted.reconciler
                  .update(suspense(label("i", "still loading"), {waits_on(gate.pending_work, "two")}))
                  .has_value());
  EXPECT_EQ(mounted.html(), "<main><i>'still loading'</i></main>");

  gate.open();
  EXPECT_EQ(mounted.html(), "<main><p>'two'</p></main>");
  EXPECT_TRUE(mounted.dom.rejected_calls().empty());
}

TEST(Suspense, RemovingTheSuspendedComponentReleasesTheBoundary) {
  Gate gate;
  Mounted mounted{suspense(label("i", "loading"), {waits_on(gate.pending_work, "ready")})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><i>'loading'</i></main>");

  ASSERT_TRUE(mounted.reconciler.update(suspense(label("i", "loading"), {label("p", "static")}))
                  .has_value());
  EXPECT_EQ(mounted.html(), "<main><p>'static'</p></main>");
}

TEST(Suspense, AnInnerBoundaryCatchesItsOwnPendingWork) {
  Gate gate;
  Mounted mounted{suspense(label("i", "outer"),
                           {label("u", "head"),
                            suspense(label("i", "inner"), {waits_on(gate.pending_work, "ready")})})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><u>'head'</u><i>'inner'</i></main>");

  gate.open();
  EXPECT_EQ(mounted.html(), "<main><u>'head'</u><p>'ready'</p></main>");
}

TEST(Suspense, SuspendingOutsideABoundaryFails) {
  Gate gate;
  Mounted mounted{waits_on(gate.pending_work, "ready")};
  ASSERT_FALSE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.mount_result.error().kind(), DomErrorKind::InvalidSuspend);
}

TEST(Suspense, SuspendingFromTheFallbackFails) {
  Gate content_gate;
  Gate fallback_gate;
  Mounted mounted{suspense(waits_on(fallback_gate.pending_work, "fallback"),
                           {waits_on(content_gate.pending_work, "content")})};
  ASSERT_FALSE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.mount_result.error().kind(), DomErrorKind::InvalidSuspend);
}

TEST(Suspense, SuspendingOnCompletedWorkFails) {
  Gate gate;
  gate.open();
  Mounted mounted{suspense(label("i", "loading"), {component_of([pending_work = gate.pending_work] {
                             return suspend(*pending_work);
                           })})};
  ASSERT_FALSE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.mount_result.error().kind(), DomErrorKind::InvalidSuspend);
}

TEST(Suspense, AFailedMountLeavesNoNodesAndNoLiveListeners) {
  Gate gate;
  int clicks = 0;
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  const Node tree = fragment_of({element("button")
                                     .event("click", [&clicks] { ++clicks; })
                                     .child(text_node("go"))
                                     .build(),
                                 waits_on(gate.pending_work, "ready")});

  {
    auto root = RenderRoot::create(dom, tree, host);
    ASSERT_FALSE(root.has_value());
    EXPECT_EQ(root.error().kind(), DomErrorKind::InvalidSuspend);
  }
  EXPECT_EQ(dom.describe(host), "<main></main>");
  EXPECT_TRUE(dom.rejected_calls().empty());

  // The reconciler is gone; a click on the button it left behind must not
  // reach it.
  for (std::uint64_t node_id = 1; node_id <= dom.node_count(); ++node_id) {
    dom.fire_browser_event(DomNodeId{node_id}, "click");
  }
  EXPECT_EQ(clicks, 0);
  EXPECT_TRUE(dom.rejected_calls().empty());
}

TEST(Suspense, CompletingAfterTheBoundaryWasRemovedIsHarmless) {
  Gate gate;
  Mounted mounted{suspense(label("i", "loading"), {waits_on(gate.pending_work, "ready")})};
  ASSERT_TRUE(mounted.mount_result.has_value());

  ASSERT_TRUE(mounted.reconciler.remove().has_value());
  EXPECT_EQ(mounted.html(), "<main></main>");
  gate.open();
  EXPECT_EQ(mounted.html(), "<main></main>");
  EXPECT_TRUE(mounted.dom.rejected_calls().empty());
}

TEST(Suspense, RemovingASuspendedBoundaryLeavesNothingBehind) {
  Gate gate;
  Mounted mounted{fragment_of({label("b", "before"),
                               suspense(label("i", "loading"), {waits_on(gate.pending_work, "ready")})})};
  ASSERT_TRUE(mounted.mount_result.has_value());

  ASSERT_TRUE(mounted.reconciler.update(fragment_of({label("b", "before")})).has_value());
  EXPECT_EQ(mounted.html(), "<main><b>'before'</b></main>");
  EXPECT_TRUE(mounted.dom.rejected_calls().empty());
}

namespace {

// A keyed boundary whose child either waits on the gate or is ready.
Node keyed_boundary(const Gate& gate, std::string key_text, bool waits) {
  return Node{SuspenseNode{
      .key = key_text,
      .fallback = std::make_shared<Node>(label("i", "loading " + key_text)),
      .children = {waits ? waits_on(gate.pending_work, key_text) : label("p", key_text)},
  }};
}

}  // namespace

TEST(Suspense, TheBoundaryBehavesInKeyedLists) {
  Gate gate;
  auto item = [&gate](std::string key_text, bool waits) {
    return keyed_boundary(gate, std::move(key_text), waits);
  };
  Mounted mounted{fragment_of({item("a", false), item("b", true)})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><p>'a'</p><i>'loading b'</i></main>");

  ASSERT_TRUE(mounted.reconciler.update(fragment_of({item("b", true), item("a", false)})).has_value());
  EXPECT_EQ(mounted.html(), "<main><i>'loading b'</i><p>'a'</p></main>");

  gate.open();
  EXPECT_EQ(mounted.html(), "<main><p>'b'</p><p>'a'</p></main>");
  EXPECT_TRUE(mounted.dom.rejected_calls().empty());
}

TEST(Suspense, ANewSuspendedBoundaryAddedToAKeyedListShowsItsFallbackInPlace) {
  Gate at_end_gate;
  Mounted at_end{fragment_of({keyed_boundary(at_end_gate, "a", false)})};
  ASSERT_TRUE(at_end.mount_result.has_value());
  ASSERT_TRUE(at_end.reconciler
                  .update(fragment_of({keyed_boundary(at_end_gate, "a", false),
                                       keyed_boundary(at_end_gate, "b", true)}))
                  .has_value());
  EXPECT_EQ(at_end.html(), "<main><p>'a'</p><i>'loading b'</i></main>");
  at_end_gate.open();
  EXPECT_EQ(at_end.html(), "<main><p>'a'</p><p>'b'</p></main>");

  Gate at_front_gate;
  Mounted at_front{fragment_of({keyed_boundary(at_front_gate, "a", false)})};
  ASSERT_TRUE(at_front.mount_result.has_value());
  ASSERT_TRUE(at_front.reconciler
                  .update(fragment_of({keyed_boundary(at_front_gate, "b", true),
                                       keyed_boundary(at_front_gate, "a", false)}))
                  .has_value());
  EXPECT_EQ(at_front.html(), "<main><i>'loading b'</i><p>'a'</p></main>");
  at_front_gate.open();
  EXPECT_EQ(at_front.html(), "<main><p>'b'</p><p>'a'</p></main>");
  EXPECT_TRUE(at_end.dom.rejected_calls().empty());
  EXPECT_TRUE(at_front.dom.rejected_calls().empty());
}

TEST(Suspense, ContentChangedWhileSuspendedStaysOutOfTheHost) {
  Gate gate;
  Mounted mounted{suspense(label("i", "loading"),
                           {label("u", "one"), waits_on(gate.pending_work, "ready")})};
  ASSERT_TRUE(mounted.mount_result.has_value());

  ASSERT_TRUE(mounted.reconciler
                  .update(suspense(label("i", "loading"), {label("u", "one"), label("em", "new"),
                                                           waits_on(gate.pending_work, "ready")}))
                  .has_value());
  EXPECT_EQ(mounted.html(), "<main><i>'loading'</i></main>");

  gate.open();
  EXPECT_EQ(mounted.html(), "<main><u>'one'</u><em>'new'</em><p>'ready'</p></main>");
  EXPECT_TRUE(mounted.dom.rejected_calls().empty());
}

TEST(Suspense, CompletingAfterTheReconcilerWasDestroyedIsHarmless) {
  Gate gate;
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  {
    Reconciler reconciler{dom};
    ASSERT_TRUE(
        reconciler.mount(suspense(label("i", "loading"), {waits_on(gate.pending_work, "ready")}), host)
            .has_value());
  }
  const std::string html_before = dom.describe(host);
  gate.open();
  EXPECT_TRUE(gate.pending_work->is_complete());
  EXPECT_EQ(dom.describe(host), html_before);
  EXPECT_TRUE(dom.rejected_calls().empty());
}

// Effects run after the render, so a component can suspend again
// before the ones it queued have run.
// Each time a component waits again it must not add another listener,
// or one completion renders it once per earlier wait.
TEST(Suspense, WaitingAgainOnOnePendingWorkRendersOnceWhenItCompletes) {
  Gate gate;
  int renders = 0;
  std::optional<State<bool>> waiting;
  Mounted mounted{suspense(label("i", "loading"),
                           {component_of([&gate, &renders, &waiting] {
                             waiting = use_state<bool>(true);
                             ++renders;
                             return waiting->get() ? suspend(*gate.pending_work) : label("p", "ready");
                           })})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  for (int wait = 0; wait < 5; ++wait) {
    waiting->set(false);
    waiting->set(true);
  }
  renders = 0;

  gate.open();

  EXPECT_EQ(renders, 1);
}

TEST(Suspense, EffectsQueuedBeforeASuspendedRenderDoNotRunItsBody) {
  QueuedFlushStrategy queued;
  Gate gate;
  std::vector<std::string> log;
  auto tree = [&gate, &log](bool waits) {
    return suspense(label("i", "loading"),
                    {component_of([pending_work = gate.pending_work, &log, waits] {
                      const std::string phase = waits ? "waiting" : "ready";
                      use_effect([&log, phase] -> EffectBody {
                        return EffectBody{.run = [&log, phase] { log.push_back(phase); }};
                      });
                      return waits ? suspend(*pending_work) : label("p", "ready");
                    })});
  };
  Mounted mounted{tree(false)};
  ASSERT_TRUE(mounted.mount_result.has_value());

  ASSERT_TRUE(mounted.reconciler.update(tree(true)).has_value());
  queued.run_pending();

  EXPECT_EQ(std::ranges::count(log, "waiting"), 0);
}

// ---- Server rendering -------------------------------------------------

TEST(SuspenseServer, RendersTheChildrenBetweenMarkersWhenNothingSuspends) {
  EXPECT_EQ(render_to_string(suspense(label("i", "loading"), {label("p", "ready")})),
            "<!--graft:suspense--><p>ready</p><!--/graft:suspense-->");
}

TEST(SuspenseServer, RendersTheFallbackWhenAComponentSuspends) {
  Gate gate;
  EXPECT_EQ(render_to_string(suspense(label("i", "loading"),
                                      {label("u", "head"), waits_on(gate.pending_work, "ready")})),
            "<!--graft:suspense-fallback--><i>loading</i><!--/graft:suspense-->");
}

// Nothing would ever wake a boundary waiting on this one, so it does
// not ask for the fallback.
TEST(SuspenseServer, CompletedWorkDoesNotShowTheFallback) {
  Gate gate;
  gate.open();
  const Node waits_anyway = component_of([pending_work = gate.pending_work] {
    return suspend(*pending_work);
  });
  EXPECT_EQ(render_to_string(suspense(label("i", "loading"), {waits_anyway})),
            "<!--graft:suspense--><!--/graft:suspense-->");
}

TEST(SuspenseServer, AnInnerBoundaryDoesNotSuspendTheOuterOne) {
  Gate gate;
  EXPECT_EQ(render_to_string(suspense(
                label("i", "outer"),
                {label("u", "head"),
                 suspense(label("i", "inner"), {waits_on(gate.pending_work, "ready")})})),
            "<!--graft:suspense--><u>head</u><!--graft:suspense-fallback--><i>inner</i>"
            "<!--/graft:suspense--><!--/graft:suspense-->");
}

TEST(SuspenseServer, MarkersKeepNeighbouringTextApart) {
  EXPECT_EQ(render_to_string(fragment_of(
                {text_node("a"), suspense(text_node("x"), {text_node("b")}), text_node("c")})),
            "a<!--graft:suspense-->b<!--/graft:suspense-->c");
}

// ---- Hydration --------------------------------------------------------

namespace {

Node boundary_on(std::shared_ptr<PendingWork> pending_work) {
  return suspense(label("i", "loading"), {waits_on(std::move(pending_work), "ready")});
}

}  // namespace

TEST(SuspenseHydration, ServerContentAndReadyClientAdoptTheContent) {
  Gate server_gate;
  server_gate.open();
  Gate client_gate;
  client_gate.open();
  ServerPage page{boundary_on(server_gate.pending_work)};
  EXPECT_EQ(page.html_before, "<main><!--graft:suspense--><p>'ready'</p><!--/graft:suspense--></main>");

  ASSERT_TRUE(page.reconciler.hydrate(boundary_on(client_gate.pending_work), page.host).has_value());
  EXPECT_EQ(page.dom.node_count(), page.nodes_before);
  EXPECT_EQ(page.dom.describe(page.host), page.html_before);
}

TEST(SuspenseHydration, ServerContentAndSuspendedClientFailAsAMismatch) {
  Gate server_gate;
  server_gate.open();
  Gate client_gate;
  ServerPage page{boundary_on(server_gate.pending_work)};

  const auto result = page.reconciler.hydrate(boundary_on(client_gate.pending_work), page.host);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(page.dom.describe(page.host), "<main></main>");
  EXPECT_TRUE(page.dom.rejected_calls().empty());

  client_gate.open();
  EXPECT_EQ(page.dom.describe(page.host), "<main></main>");
}

TEST(SuspenseHydration, ServerFallbackAndSuspendedClientAdoptTheFallback) {
  Gate server_gate;
  Gate client_gate;
  ServerPage page{boundary_on(server_gate.pending_work)};
  EXPECT_EQ(page.html_before,
            "<main><!--graft:suspense-fallback--><i>'loading'</i><!--/graft:suspense--></main>");
  const DomNodeId server_fallback = page.child_at(1);

  ASSERT_TRUE(page.reconciler.hydrate(boundary_on(client_gate.pending_work), page.host).has_value());
  EXPECT_EQ(page.dom.describe(page.host), page.html_before);
  EXPECT_EQ(page.child_at(1), server_fallback);

  client_gate.open();
  EXPECT_EQ(page.dom.describe(page.host),
            "<main><!--graft:suspense-fallback--><!--/graft:suspense--><p>'ready'</p></main>");
  EXPECT_FALSE(page.host_holds(server_fallback));
  EXPECT_TRUE(page.dom.rejected_calls().empty());
}

TEST(SuspenseHydration, ServerFallbackAndReadyClientReplaceTheFallbackWithContent) {
  Gate server_gate;
  Gate client_gate;
  client_gate.open();
  ServerPage page{boundary_on(server_gate.pending_work)};

  ASSERT_TRUE(page.reconciler.hydrate(boundary_on(client_gate.pending_work), page.host).has_value());
  EXPECT_EQ(page.dom.describe(page.host),
            "<main><!--graft:suspense-fallback--><p>'ready'</p><!--/graft:suspense--></main>");
  EXPECT_TRUE(page.dom.rejected_calls().empty());
}

TEST(SuspenseHydration, SiblingsKeepTheirPlaceAroundASwitchingBoundary) {
  auto page_tree = [](std::shared_ptr<PendingWork> pending_work) {
    return fragment_of({label("b", "before"), boundary_on(std::move(pending_work)), label("b", "after")});
  };

  Gate fallback_server;
  Gate suspended_client;
  ServerPage stays_fallback{page_tree(fallback_server.pending_work)};
  ASSERT_TRUE(stays_fallback.reconciler
                  .hydrate(page_tree(suspended_client.pending_work), stays_fallback.host)
                  .has_value());
  EXPECT_EQ(stays_fallback.dom.describe(stays_fallback.host), stays_fallback.html_before);
  suspended_client.open();
  EXPECT_EQ(stays_fallback.dom.describe(stays_fallback.host),
            "<main><b>'before'</b><!--graft:suspense-fallback--><!--/graft:suspense--><p>'ready'</p>"
            "<b>'after'</b></main>");

  Gate other_server;
  Gate ready_client;
  ready_client.open();
  ServerPage to_content{page_tree(other_server.pending_work)};
  ASSERT_TRUE(
      to_content.reconciler.hydrate(page_tree(ready_client.pending_work), to_content.host).has_value());
  EXPECT_EQ(to_content.dom.describe(to_content.host),
            "<main><b>'before'</b><!--graft:suspense-fallback--><p>'ready'</p><!--/graft:suspense-->"
            "<b>'after'</b></main>");
}

TEST(SuspenseHydration, HandlersInAdoptedContentFire) {
  int clicks = 0;
  auto tree = [&clicks] {
    return suspense(label("i", "loading"),
                    {element("button").event("click", [&clicks] { ++clicks; }).build()});
  };
  ServerPage page{tree()};
  ASSERT_TRUE(page.reconciler.hydrate(tree(), page.host).has_value());

  page.dom.fire_browser_event(page.child_at(1), "click");
  EXPECT_EQ(clicks, 1);
}

TEST(SuspenseHydration, AMismatchInsideTheBoundaryFailsCleanly) {
  ServerPage page{suspense(label("i", "loading"), {label("p", "ready")})};
  const auto result =
      page.reconciler.hydrate(suspense(label("i", "loading"), {label("span", "ready")}), page.host);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(page.dom.describe(page.host), "<main></main>");
  EXPECT_TRUE(page.dom.rejected_calls().empty());
}

TEST(SuspenseHydration, ExtraNodesBeforeTheEndMarkerFail) {
  ServerPage page{suspense(label("i", "loading"), {label("p", "one"), label("p", "two")})};
  const auto result = page.reconciler.hydrate(suspense(label("i", "loading"), {label("p", "one")}), page.host);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(page.dom.describe(page.host), "<main></main>");
  EXPECT_TRUE(page.dom.rejected_calls().empty());
}

TEST(SuspenseHydration, AMissingEndMarkerFails) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  ASSERT_TRUE(graft::test::load_markup(dom, host, "<!--graft:suspense--><p>ready</p>"));
  Reconciler reconciler{dom};
  const auto result = reconciler.hydrate(suspense(label("i", "loading"), {label("p", "ready")}), host);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(dom.describe(host), "<main></main>");
  EXPECT_TRUE(dom.rejected_calls().empty());
}

TEST(SuspenseHydration, MarkupWithoutABoundaryFails) {
  ServerPage page{label("p", "ready")};
  const auto result = page.reconciler.hydrate(suspense(label("i", "loading"), {label("p", "ready")}), page.host);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(page.dom.describe(page.host), "<main></main>");
  EXPECT_TRUE(page.dom.rejected_calls().empty());
}

TEST(SuspenseHydration, ABoundaryMarkerWhereTheClientHasNoBoundaryFails) {
  ServerPage page{suspense(label("i", "loading"), {label("p", "ready")})};
  const auto result = page.reconciler.hydrate(label("p", "ready"), page.host);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(page.dom.describe(page.host), "<main></main>");
  EXPECT_TRUE(page.dom.rejected_calls().empty());
}
