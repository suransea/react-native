/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#if defined(__ANDROID__) || \
    defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
#include <react/renderer/components/scrollview/ScrollViewShadowNode.h>
#include <react/renderer/components/view/ViewShadowNode.h>
#include "SkiaSurfaceTest.h"

namespace facebook::react {
namespace {

using SkiaAccessibilityTest = SkiaSurfaceTest;

TEST_F(SkiaAccessibilityTest, scrollResponderPreservesAccessibleChildren) {
  constexpr SurfaceId surface = -3;
  skia::attach(surface, [] {}, {});
  ShadowView scroll;
  scroll.tag = 10;
  scroll.surfaceId = surface;
  scroll.componentHandle = ScrollViewShadowNode::Handle();
  auto scrollProps = std::make_shared<ScrollViewProps>();
  scrollProps->events.bits.set(
      static_cast<size_t>(ViewEvents::Offset::ResponderRelease));
  scroll.props = scrollProps;
  scroll.layoutMetrics.frame.size = {100, 100};
  auto state = std::make_shared<ScrollViewState>();
  state->contentBoundingRect.size = {100, 200};
  scroll.state = std::make_shared<ScrollViewShadowNode::ConcreteState>(
      state, ShadowNodeFamily::Weak{});

  ShadowView child;
  child.surfaceId = surface;
  child.tag = 20;
  child.componentHandle = ViewShadowNode::Handle();
  auto childProps = std::make_shared<ViewProps>();
  childProps->accessible = true;
  childProps->accessibilityLabel = "Show replies";
  child.props = childProps;
  child.layoutMetrics.frame.size = {80, 30};

  ShadowViewMutationList projected;
  skia::mount(
      {surface,
       1,
       {ShadowViewMutation::CreateMutation(scroll),
        ShadowViewMutation::CreateMutation(child),
        ShadowViewMutation::InsertMutation(surface, scroll, 0),
        ShadowViewMutation::InsertMutation(scroll.tag, child, 0)},
       {}},
      projected);
  const auto nodes = skia::semantics(surface, surface);
  auto explicitScroll = scroll;
  auto explicitProps = std::make_shared<ScrollViewProps>();
  explicitProps->onAccessibilityTap = true;
  explicitProps->accessibilityLabel = "Scroll to latest";
  explicitScroll.props = explicitProps;
  skia::mount(
      {surface,
       2,
       {ShadowViewMutation::UpdateMutation(scroll, explicitScroll, surface)},
       {}},
      projected);
  const auto explicitNodes = skia::semantics(surface, surface);
  skia::detach(surface);
  ASSERT_EQ(nodes.size(), 2);
  EXPECT_EQ(nodes[0].tag, scroll.tag);
  EXPECT_TRUE(nodes[0].flags & skia::ScrollForward);
  EXPECT_FALSE(nodes[0].flags & skia::Clickable);
  EXPECT_TRUE(nodes[0].label.empty());
  EXPECT_EQ(nodes[1].tag, child.tag);
  EXPECT_EQ(nodes[1].label, "Show replies");
  ASSERT_FALSE(explicitNodes.empty());
  EXPECT_EQ(explicitNodes.front().tag, scroll.tag);
  EXPECT_TRUE(explicitNodes.front().flags & skia::Clickable);
  EXPECT_EQ(explicitNodes.front().label, "Scroll to latest");
}
} // namespace
} // namespace facebook::react
#endif
