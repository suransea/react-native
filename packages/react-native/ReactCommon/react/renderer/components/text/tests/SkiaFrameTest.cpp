/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#if defined(__ANDROID__) || \
    defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

#ifdef __ANDROID__
#include <react/renderer/components/image/ImageShadowNode.h>
#endif
#include <react/renderer/components/scrollview/ScrollViewShadowNode.h>
#include <react/renderer/components/view/ViewShadowNode.h>
#include "SkiaSurfaceTest.h"

namespace facebook::react {
namespace {

TEST(FabricSurfaceBackendTest, nativeOnlyBuildDelegatesMountingToFabric) {
  if (skia::available()) {
    GTEST_SKIP() << "Requires a native-only build";
  }
  constexpr SurfaceId surface = -8;
  skia::attach(surface, [] {}, {});
  EXPECT_FALSE(skia::contains(surface));
  EXPECT_EQ(skia::virtualComponentHandle(surface, 10), 0);
  EXPECT_EQ(skia::nativeResponderHost(surface, 10), 10);
  ShadowViewMutationList projected;
  EXPECT_FALSE(skia::mount({surface, 1, {}, {}}, projected));
  EXPECT_TRUE(projected.empty());
  EXPECT_FALSE(skia::hasVirtualTouchTarget(surface, surface, {0, 0}));
  skia::detach(surface);
}

using SkiaFrameTest = SkiaSurfaceTest;

#ifdef __ANDROID__
TEST_F(SkiaFrameTest, updatingImageRequestChangesTheMountedOwner) {
  constexpr SurfaceId surface = -93;
  skia::attach(surface, [] {}, {});
  auto props = std::make_shared<ImageProps>();
  ImageSource source;
  source.uri = "https://example.com/cover.png";
  props->sources.push_back(source);
  ShadowView image;
  image.surfaceId = surface;
  image.tag = 42;
  image.componentHandle = ImageShadowNode::Handle();
  image.props = props;
  image.layoutMetrics.frame.size = {32, 32};
  ShadowViewMutationList projected;
  skia::mount(
      {surface,
       1,
       {ShadowViewMutation::CreateMutation(image),
        ShadowViewMutation::InsertMutation(surface, image, 0)},
       {}},
      projected);
  EXPECT_TRUE(projected.empty());

  auto withHeaders = image;
  auto authenticated = std::make_shared<ImageProps>();
  source.headers.emplace_back("X-Image-Variant", "cover");
  authenticated->sources.push_back(source);
  withHeaders.props = authenticated;
  projected.clear();
  skia::mount(
      {surface,
       2,
       {ShadowViewMutation::UpdateMutation(image, withHeaders, surface)},
       {}},
      projected);
  EXPECT_EQ(projected.size(), 2u);
  if (projected.size() == 2) {
    EXPECT_EQ(projected[0].type, ShadowViewMutation::Create);
    EXPECT_EQ(projected[1].type, ShadowViewMutation::Insert);
    EXPECT_EQ(projected[0].newChildShadowView.props, authenticated);
  }

  projected.clear();
  skia::mount(
      {surface,
       3,
       {ShadowViewMutation::UpdateMutation(withHeaders, image, surface)},
       {}},
      projected);
  EXPECT_EQ(projected.size(), 2u);
  if (projected.size() == 2) {
    EXPECT_EQ(projected[0].type, ShadowViewMutation::Remove);
    EXPECT_EQ(projected[1].type, ShadowViewMutation::Delete);
  }
  skia::detach(surface);
}
#endif

TEST_F(SkiaFrameTest, animatedOpacityIsScopedToTheOwningSurface) {
  constexpr SurfaceId first = -17, second = -18;
  constexpr Tag tag = 42;
  for (auto surface : {first, second}) {
    skia::attach(surface, [] {}, {});
    ShadowView view;
    view.surfaceId = surface;
    view.tag = tag;
    view.componentHandle = ViewShadowNode::Handle();
    view.props = std::make_shared<ViewProps>();
    view.layoutMetrics.frame.size = {32, 32};
    ShadowViewMutationList projected;
    skia::mount(
        {surface,
         1,
         {ShadowViewMutation::CreateMutation(view),
          ShadowViewMutation::InsertMutation(surface, view, 0)},
         {}},
        projected);
  }
  auto opacity = [](SurfaceId surface) {
    const auto entries = skia::frame(surface, surface);
    float alpha;
    std::memcpy(&alpha, &entries.at(8), sizeof(alpha));
    return alpha;
  };
  EXPECT_TRUE(skia::updateAnimated(second, tag, 0.25f, nullptr));
  EXPECT_EQ(opacity(first), 1.0f);
  EXPECT_EQ(opacity(second), 0.25f);
  skia::detach(second);
  EXPECT_FALSE(skia::updateAnimated(second, tag, 0.5f, nullptr));
  EXPECT_EQ(opacity(first), 1.0f);
  skia::detach(first);
}

TEST_F(SkiaFrameTest, shadowPaintBoundsPreserveTheFollowingSibling) {
  constexpr SurfaceId surface = -89;
  skia::attach(surface, [] {}, {});
  ShadowView card;
  card.surfaceId = surface;
  card.tag = 41;
  card.componentHandle = ViewShadowNode::Handle();
  auto props = std::make_shared<ViewProps>();
  props->backgroundColor = whiteColor();
  props->shadowColor = blackColor();
  props->shadowOpacity = 1;
#ifdef __ANDROID__
  props->elevation = 8;
#endif
  props->shadowRadius = 4;
  props->shadowOffset = {0, 4};
  card.props = props;
  card.layoutMetrics.frame.size = {32, 32};
  auto sibling = card;
  sibling.tag = 42;
  sibling.props = std::make_shared<ViewProps>();
  ShadowViewMutationList projected;
  skia::mount(
      {surface,
       1,
       {ShadowViewMutation::CreateMutation(card),
        ShadowViewMutation::InsertMutation(surface, card, 0),
        ShadowViewMutation::CreateMutation(sibling),
        ShadowViewMutation::InsertMutation(surface, sibling, 1)},
       {}},
      projected);
  skia::HitFrameHandle hits;
  const auto frame = skia::frame(surface, surface, hits);
  ASSERT_TRUE(hits);
  ASSERT_GT(frame.size(), 4);
  const auto next = 1 + skia::frameEntryWords(frame.at(3));
#ifndef __ANDROID__
  EXPECT_EQ(frame.at(2), card.tag);
  EXPECT_EQ(frame.at(next + 1), sibling.tag);
  EXPECT_EQ(frame.at(3), skia::RasterWithPaintBounds);
  uint32_t pixels[32]{};
  ASSERT_TRUE(
      skia::rasterNode(
          surface, card.tag, frame.at(4), pixels, 32, 1, 128, 1, 0, 34));
  EXPECT_NE(pixels[16], 0u);
#else
  EXPECT_EQ(frame.at(2), sibling.tag);
  EXPECT_EQ(frame.at(next + 1), card.tag);
  EXPECT_TRUE(frame.at(next + 2) & skia::ElevatedOutline);
  auto lowered = card;
  lowered.props = sibling.props;
  skia::mount(
      {surface,
       2,
       {ShadowViewMutation::UpdateMutation(card, lowered, surface)},
       {}},
      projected);
  const auto flat = skia::frame(surface, surface);
  EXPECT_EQ(flat.at(2), card.tag);
  EXPECT_EQ(flat.at(2 + skia::frameEntryWords(flat.at(3))), sibling.tag);
#endif
  skia::detach(surface);
}

TEST_F(SkiaFrameTest, rasterRevisionTracksLocalContentAcrossTagReuse) {
  constexpr SurfaceId surface = -9;
  skia::attach(surface, [] {}, {});
  ShadowView view;
  view.surfaceId = surface;
  view.tag = 10;
  view.componentHandle = ViewShadowNode::Handle();
  view.layoutMetrics.frame.size = {16, 16};
  view.props = std::make_shared<ViewProps>();
  ShadowViewMutationList projected;
  auto mount = [&](int transaction, ShadowViewMutationList changes) {
    skia::mount({surface, transaction, std::move(changes), {}}, projected);
  };
  auto revision = [&] { return skia::frame(surface, surface).at(4); };
  uint32_t pixels[16 * 16];
  auto raster = [&](int version) {
    return skia::rasterNode(
        surface, view.tag, version, pixels, 16, 16, 64, 1, 0, 0);
  };

  mount(
      1,
      {ShadowViewMutation::CreateMutation(view),
       ShadowViewMutation::InsertMutation(surface, view, 0)});
  int original = revision();
  EXPECT_TRUE(raster(original));
  auto moved = view;
  moved.layoutMetrics.frame.origin.y = 30;
  mount(2, {ShadowViewMutation::UpdateMutation(view, moved, surface)});
  EXPECT_EQ(revision(), original);
  auto resized = moved;
  resized.layoutMetrics.frame.size.width = 12;
  mount(3, {ShadowViewMutation::UpdateMutation(moved, resized, surface)});
  EXPECT_NE(revision(), original);
  EXPECT_FALSE(raster(original));
  mount(
      4,
      {ShadowViewMutation::RemoveMutation(surface, resized, 0),
       ShadowViewMutation::DeleteMutation(resized),
       ShadowViewMutation::CreateMutation(view),
       ShadowViewMutation::InsertMutation(surface, view, 0)});
  EXPECT_FALSE(raster(original));
  EXPECT_TRUE(raster(revision()));
  skia::detach(surface);
}

TEST_F(SkiaFrameTest, animatedScrollPositionsEmbeddedControlAtDrawOffset) {
  constexpr SurfaceId surface = -5;
  skia::attach(surface, [] {}, {});
  ShadowView scroll;
  scroll.surfaceId = surface;
  scroll.tag = 10;
  scroll.componentHandle = ScrollViewShadowNode::Handle();
  scroll.props = std::make_shared<ScrollViewProps>();
  scroll.eventEmitter = std::make_shared<ScrollViewEventEmitter>(
      nullptr, EventDispatcher::Weak{});
  scroll.layoutMetrics.frame.size = {100, 100};
  auto state = std::make_shared<ScrollViewState>();
  state->contentBoundingRect.size = {100, 250};
  scroll.state = std::make_shared<ScrollViewShadowNode::ConcreteState>(
      state, ShadowNodeFamily::Weak{});

  ShadowView control;
  control.surfaceId = surface;
  control.tag = 20;
  control.componentName = "EmbeddedControl";
  control.componentHandle =
      reinterpret_cast<ComponentHandle>(control.componentName);
  control.props = std::make_shared<ViewProps>();
  control.layoutMetrics.frame = {{0, 0}, {80, 75}};
  ShadowViewMutationList projected;
  skia::mount(
      {surface,
       1,
       {ShadowViewMutation::CreateMutation(scroll),
        ShadowViewMutation::CreateMutation(control),
        ShadowViewMutation::InsertMutation(surface, scroll, 0),
        ShadowViewMutation::InsertMutation(scroll.tag, control, 0)},
       {}},
      projected);

  constexpr float density = 2;
  auto previous = skia::platformGeometry(surface, density);
  EXPECT_TRUE(skia::scrollTo(surface, scroll.tag, {0, 55}, false, true));
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  std::vector<int32_t> geometry;
  const auto draw = skia::frame(surface, surface, density, geometry);
  ASSERT_GE(draw.size(), 24u);
  ASSERT_GE(geometry.size(), 8u);
  ASSERT_GE(previous.size(), 8u);
  ASSERT_EQ(draw[2], scroll.tag);
  ASSERT_EQ(geometry[0], control.tag);
  float offset;
  std::memcpy(&offset, &draw[10], sizeof(offset));
  // A native hit leaves the synthetic gesture path empty. The exposed strip
  // immediately below the control belongs to the scene's scroll view.
  const float bottom = control.layoutMetrics.frame.size.height - offset;
  auto inside = skia::gesturePath(surface, surface, {10, bottom - 1}, density);
  auto below = skia::gesturePath(surface, surface, {10, bottom + 1}, density);
  EXPECT_TRUE(inside.empty());
  ASSERT_FALSE(below.empty());
  EXPECT_EQ(below.front(), scroll.tag);
  EXPECT_GT(offset, 0);
  EXPECT_NE(geometry[2], previous[2]);
  EXPECT_EQ(geometry[2], std::round(-offset * density));
  EXPECT_EQ(previous[3], -1);
  EXPECT_EQ(geometry[3], 0);
  EXPECT_EQ(geometry[4], std::round(offset * density));

#ifdef __ANDROID__
  // Mounting an unrelated scene node after scrolling must leave native layout
  // alone.
  EXPECT_TRUE(skia::scrollTo(surface, scroll.tag, {0, 35}, false, false));
  skia::frame(surface, surface, density, geometry);
  ASSERT_GE(geometry.size(), 8u);
  EXPECT_EQ(geometry[2], -70);
  ShadowView sibling;
  sibling.surfaceId = surface;
  sibling.tag = 30;
  sibling.componentHandle = ViewShadowNode::Handle();
  sibling.props = std::make_shared<ViewProps>();
  sibling.layoutMetrics.frame.size = {10, 10};
  projected.clear();
  skia::mount(
      {surface,
       2,
       {ShadowViewMutation::CreateMutation(sibling),
        ShadowViewMutation::InsertMutation(surface, sibling, 1)},
       {}},
      projected);
  EXPECT_TRUE(projected.empty());

  EXPECT_TRUE(skia::scrollTo(surface, scroll.tag, {0, 45}, false, false));
  auto styled = control;
  styled.props = std::make_shared<ViewProps>();
  projected.clear();
  skia::mount(
      {surface,
       3,
       {ShadowViewMutation::UpdateMutation(control, styled, scroll.tag)},
       {}},
      projected);
  ASSERT_EQ(projected.size(), 1u);
  EXPECT_EQ(projected[0].newChildShadowView.props, styled.props);
  EXPECT_EQ(
      projected[0].oldChildShadowView.layoutMetrics,
      projected[0].newChildShadowView.layoutMetrics);

  auto moved = styled;
  moved.layoutMetrics.frame = {{8, 12}, {81, 64}};
  projected.clear();
  skia::mount(
      {surface,
       4,
       {ShadowViewMutation::UpdateMutation(styled, moved, scroll.tag)},
       {}},
      projected);
  ASSERT_EQ(projected.size(), 1u);
  const auto& frame = projected[0].newChildShadowView.layoutMetrics.frame;
  EXPECT_EQ(frame.origin.x, 8);
  EXPECT_EQ(frame.origin.y, -33);
  EXPECT_EQ(frame.size.height, 64);

  // A custom native container can host its children outside the Skia surface.
  // Its children must continue receiving their projected native layout.
  auto container = control;
  container.tag = 40;
  projected.clear();
  skia::mount(
      {surface,
       5,
       {ShadowViewMutation::CreateMutation(container),
        ShadowViewMutation::RemoveMutation(surface, scroll, 0),
        ShadowViewMutation::InsertMutation(surface, container, 0),
        ShadowViewMutation::InsertMutation(container.tag, scroll, 0)},
       {}},
      projected);
  EXPECT_TRUE(skia::scrollTo(surface, scroll.tag, {0, 55}, false, false));
  // A scroll changes the native projection even when the next Fabric commit
  // only updates a virtual sibling.
  auto styledSibling = sibling;
  styledSibling.props = std::make_shared<ViewProps>();
  projected.clear();
  skia::mount(
      {surface,
       6,
       {ShadowViewMutation::UpdateMutation(sibling, styledSibling, surface)},
       {}},
      projected);
  ASSERT_EQ(projected.size(), 1u);
  EXPECT_EQ(projected[0].newChildShadowView.tag, control.tag);
  EXPECT_EQ(projected[0].newChildShadowView.layoutMetrics.frame.origin.y, -43);

  // With the control in a sibling branch it stays fixed as the list scrolls.
  projected.clear();
  skia::mount(
      {surface,
       7,
       {ShadowViewMutation::RemoveMutation(scroll.tag, moved, 0),
        ShadowViewMutation::InsertMutation(surface, moved, 2)},
       {}},
      projected);
  EXPECT_TRUE(skia::scrollTo(surface, scroll.tag, {0, 65}, false, false));
  projected.clear();
  skia::mount(
      {surface,
       8,
       {ShadowViewMutation::UpdateMutation(styledSibling, sibling, surface)},
       {}},
      projected);
  EXPECT_TRUE(projected.empty());
  geometry = skia::platformGeometry(surface, density);
  ASSERT_EQ(geometry.size(), 16u);
  EXPECT_EQ(geometry[8], moved.tag);
  EXPECT_EQ(geometry[10], 24);

  // Restoring the same control must use the latest offset and resume updates.
  projected.clear();
  skia::mount(
      {surface,
       9,
       {ShadowViewMutation::RemoveMutation(surface, moved, 2),
        ShadowViewMutation::InsertMutation(scroll.tag, moved, 0)},
       {}},
      projected);
  EXPECT_TRUE(skia::scrollTo(surface, scroll.tag, {0, 75}, false, false));
  projected.clear();
  skia::mount(
      {surface,
       10,
       {ShadowViewMutation::UpdateMutation(sibling, styledSibling, surface)},
       {}},
      projected);
  ASSERT_EQ(projected.size(), 1u);
  EXPECT_EQ(projected[0].oldChildShadowView.layoutMetrics.frame.origin.y, -53);
  EXPECT_EQ(projected[0].newChildShadowView.layoutMetrics.frame.origin.y, -63);
#endif
  skia::detach(surface);
}

TEST_F(SkiaFrameTest, declaredNativeHolderOwnsItsScrollViewUntilReparented) {
  auto surface = -21;
  skia::attach(surface, [] {}, {});
  ShadowView holder;
  holder.surfaceId = surface;
  holder.tag = 10;
  holder.componentName = "TestNativeWindow";
  holder.traits.set(ShadowNodeTraits::Trait::HostsChildrenSeparately);
  holder.componentHandle =
      reinterpret_cast<ComponentHandle>(holder.componentName);
  holder.props = std::make_shared<ViewProps>();
  holder.layoutMetrics.frame.size = {100, 100};

  auto scroll = holder;
  scroll.tag = 20;
  scroll.traits.unset(ShadowNodeTraits::Trait::HostsChildrenSeparately);
  scroll.componentHandle = ScrollViewShadowNode::Handle();
  scroll.componentName = ScrollViewComponentName;
  scroll.props = std::make_shared<ScrollViewProps>();
  auto content = holder;
  content.tag = 25;
  content.traits.unset(ShadowNodeTraits::Trait::HostsChildrenSeparately);
  content.componentName = ViewComponentName;
  content.componentHandle = ViewShadowNode::Handle();
  content.layoutMetrics.frame.size = {100, 500};

  auto child = content;
  child.tag = 30;
  ShadowViewMutationList projected;
  skia::mount(
      {surface,
       1,
       {ShadowViewMutation::CreateMutation(holder),
        ShadowViewMutation::CreateMutation(scroll),
        ShadowViewMutation::CreateMutation(content),
        ShadowViewMutation::CreateMutation(child),
        ShadowViewMutation::InsertMutation(surface, holder, 0),
        ShadowViewMutation::InsertMutation(holder.tag, scroll, 0),
        ShadowViewMutation::InsertMutation(scroll.tag, content, 0),
        ShadowViewMutation::InsertMutation(content.tag, child, 0)},
       {}},
      projected);
  bool nativeContent = false;
  for (const auto& mutation : projected) {
    if (mutation.type == ShadowViewMutation::Insert &&
        mutation.parentTag == scroll.tag &&
        mutation.newChildShadowView.tag == content.tag) {
      nativeContent = true;
    }
  }
  EXPECT_TRUE(nativeContent);
  EXPECT_EQ(skia::virtualComponentHandle(surface, content.tag), 0);
  EXPECT_TRUE(skia::setPortal(surface, content.tag, false));
  EXPECT_EQ(skia::nativeResponderHost(surface, scroll.tag), scroll.tag);
  EXPECT_EQ(skia::nativeResponderHost(surface, child.tag), content.tag);
  EXPECT_EQ(skia::frame(surface, content.tag).at(2), child.tag);
#ifndef __ANDROID__
  EXPECT_EQ(skia::nativeContentHosts(surface), std::vector<Tag>{content.tag});
#endif
  EXPECT_FALSE(skia::scrollTo(surface, scroll.tag, {0, 60}, false, false));
  EXPECT_FALSE(skia::scrollTo(surface, scroll.tag, {}, true, true));
  projected.clear();
  skia::mount(
      {surface,
       2,
       {ShadowViewMutation::RemoveMutation(scroll.tag, content, 0),
        ShadowViewMutation::InsertMutation(surface, content, 0)},
       {}},
      projected);
  EXPECT_EQ(skia::nativeResponderHost(surface, child.tag), surface);
  EXPECT_EQ(skia::frame(surface, surface).at(2), content.tag);
  EXPECT_EQ(
      skia::virtualComponentHandle(surface, content.tag),
      content.componentHandle);
  EXPECT_FALSE(skia::setPortal(surface, content.tag, true));
  EXPECT_TRUE(skia::nativeContentHosts(surface).empty());
  skia::detach(surface);
}

TEST_F(SkiaFrameTest, redirectedPageOwnsItsEmbeddedGeometry) {
  constexpr SurfaceId surface = -6;
  skia::attach(surface, [] {}, {});
  ShadowView pager;
  pager.tag = 10;
  pager.surfaceId = surface;
  pager.componentName = "RNCViewPager";
  pager.componentHandle =
      reinterpret_cast<ComponentHandle>(pager.componentName);
  pager.props = std::make_shared<ViewProps>();
  pager.layoutMetrics.frame = {{20, 30}, {100, 100}};

  ShadowView page = pager;
  page.tag = 15;
  page.componentName = ViewComponentName;
  page.componentHandle = ViewShadowNode::Handle();
  page.layoutMetrics.frame = {{40, 50}, {100, 100}};
  ShadowView control = pager;
  control.tag = 20;
  control.componentName = "EmbeddedControl";
  control.componentHandle =
      reinterpret_cast<ComponentHandle>(control.componentName);
  control.layoutMetrics.frame = {{5, 10}, {30, 30}};

  ShadowViewMutationList projected;
  skia::mount(
      {surface,
       1,
       {ShadowViewMutation::CreateMutation(pager),
        ShadowViewMutation::CreateMutation(page),
        ShadowViewMutation::CreateMutation(control),
        ShadowViewMutation::InsertMutation(surface, pager, 0),
        ShadowViewMutation::InsertMutation(pager.tag, page, 0),
        ShadowViewMutation::InsertMutation(page.tag, control, 0)},
       {}},
      projected);
  std::vector<int32_t> rootGeometry;
  std::vector<int32_t> pageGeometry;
  EXPECT_TRUE(skia::setPortal(surface, page.tag, true));
  skia::frame(surface, surface, 2, rootGeometry);
  skia::frame(surface, page.tag, 2, pageGeometry);
  ASSERT_EQ(rootGeometry.size(), 8u);
  EXPECT_EQ(rootGeometry[0], pager.tag);
  ASSERT_EQ(pageGeometry.size(), 8u);
  EXPECT_EQ(pageGeometry[0], control.tag);
  EXPECT_EQ(pageGeometry[1], 10);
  EXPECT_EQ(pageGeometry[2], 20);

  // Move the only embedded leaf out of the page, then back into it.
  for (bool restore : {false, true}) {
    const Tag from = restore ? surface : page.tag;
    const Tag to = restore ? page.tag : surface;
    projected.clear();
    skia::mount(
        {surface,
         restore ? 3 : 2,
         {ShadowViewMutation::RemoveMutation(from, control, restore ? 1 : 0),
          ShadowViewMutation::InsertMutation(to, control, restore ? 0 : 1)},
         {}},
        projected);
    skia::setPortal(surface, page.tag, true);
    rootGeometry.clear();
    pageGeometry.clear();
    skia::frame(surface, surface, 2, rootGeometry);
    skia::frame(surface, page.tag, 2, pageGeometry);
    ASSERT_EQ(rootGeometry.size(), restore ? 8u : 16u);
    EXPECT_EQ(rootGeometry[0], pager.tag);
    ASSERT_EQ(pageGeometry.size(), restore ? 8u : 0u);
    const auto& geometry = restore ? pageGeometry : rootGeometry;
    const size_t offset = restore ? 0 : 8;
    EXPECT_EQ(geometry[offset], control.tag);
    EXPECT_EQ(geometry[offset + 1], 10);
    EXPECT_EQ(geometry[offset + 2], 20);
  }
  skia::detach(surface);
}

} // namespace
} // namespace facebook::react
#endif
