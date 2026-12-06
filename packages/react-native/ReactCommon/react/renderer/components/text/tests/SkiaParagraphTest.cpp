/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#if defined(__ANDROID__) || \
    defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
#include <gtest/gtest.h>
#include <react/renderer/components/text/ParagraphShadowNode.h>
#include <react/renderer/components/text/SkiaSurface.h>
#include <cmath>

namespace facebook::react {
namespace {

class SkiaParagraphTest : public ::testing::Test {
 protected:
  static constexpr SurfaceId surfaceId = -1;
  void SetUp() override {
    if (!skia::available()) {
      GTEST_SKIP() << "Skia was omitted from this build";
    }
    skia::attach(surfaceId, [] {}, {});
  }
  void TearDown() override {
    skia::detach(surfaceId);
  }
};

TEST_F(SkiaParagraphTest, reportsMixedTextAndNewlinesAcrossReflow) {
  AttributedString text;
  AttributedString::Fragment fragment;
  fragment.string = "中文 👩🏽‍💻 inline text\n\n第二段 😁";
  fragment.textAttributes.fontSize = 16;
  fragment.textAttributes.lineHeight = 28;
  text.appendFragment(std::move(fragment));

  size_t previousCount = 0;
  for (Float width : {400.f, 80.f}) {
    LayoutConstraints constraints;
    constraints.maximumSize.width = width;
    LinesMeasurements lines;
    auto measured = skia::measure(surfaceId, text, {}, constraints, &lines);
    ASSERT_TRUE(measured.has_value());
    ASSERT_GT(lines.size(), previousCount);
    previousCount = lines.size();
    std::string reported;
    Float bottom = 0;
    for (const auto& line : lines) {
      EXPECT_FLOAT_EQ(line.frame.origin.y, bottom);
      EXPECT_GT(line.frame.size.height, 0);
      reported += line.text;
      bottom += line.frame.size.height;
    }
    EXPECT_EQ(reported, text.getString());
    EXPECT_EQ(std::ceil(bottom), measured->size.height);
    EXPECT_NEAR(lines.front().ascender, skia::baseline(text, {}, width), 1);
  }
}

TEST_F(SkiaParagraphTest, hitTestsNestedTextBeforePaintAndAfterReflow) {
  ShadowView view;
  view.tag = 10;
  view.surfaceId = surfaceId;
  view.componentHandle = ParagraphShadowNode::Handle();
  view.props = std::make_shared<ParagraphProps>();
  view.eventEmitter =
      std::make_shared<TouchEventEmitter>(nullptr, EventDispatcher::Weak{});
  view.layoutMetrics.frame.size = {240, 180};
  AttributedString text;
  AttributedString::Fragment prefix;
  prefix.string = "中文👩🏽‍💻 paragraph wraps\n";
  prefix.textAttributes.fontSize = 16;
  text.appendFragment(std::move(prefix));
  AttributedString::Fragment link;
  link.string = "Link";
  link.textAttributes.fontSize = 16;
  link.parentShadowView.tag = 11;
  link.parentShadowView.eventEmitter = view.eventEmitter;
  text.appendFragment(std::move(link));
  auto data = std::make_shared<ParagraphState>();
  data->attributedString = text;
  view.state = std::make_shared<ParagraphShadowNode::ConcreteState>(
      data, ShadowNodeFamily::Weak{});

  ShadowViewMutationList projected;
  ASSERT_TRUE(
      skia::mount(
          {surfaceId,
           1,
           {ShadowViewMutation::CreateMutation(view),
            ShadowViewMutation::InsertMutation(surfaceId, view, 0)},
           {}},
          projected));

  Point linkPoint{};
  for (Float width : {240.f, 95.f}) {
    if (width != view.layoutMetrics.frame.size.width) {
      auto previous = view;
      view.layoutMetrics.frame.size.width = width;
      ASSERT_TRUE(
          skia::mount(
              {surfaceId,
               2,
               {ShadowViewMutation::UpdateMutation(previous, view, surfaceId)},
               {}},
              projected));
    }
    LayoutConstraints constraints;
    constraints.maximumSize.width = width;
    LinesMeasurements lines;
    ASSERT_TRUE(skia::measure(surfaceId, text, {}, constraints, &lines));
    ASSERT_FALSE(lines.empty());
    const auto& last = lines.back();
    ASSERT_EQ(last.text, "Link");
    Point point{
        last.frame.origin.x + 4,
        last.frame.origin.y + last.frame.size.height / 2};
    linkPoint = point;
    auto path = skia::gesturePath(surfaceId, surfaceId, point, 1);
    ASSERT_FALSE(path.empty());
    EXPECT_EQ(path.front(), 11);
    point.x = width - 1;
    path = skia::gesturePath(surfaceId, surfaceId, point, 1);
    ASSERT_FALSE(path.empty());
    EXPECT_EQ(path.front(), view.tag);
  }

  auto previous = view;
  auto props = std::make_shared<ParagraphProps>();
  props->pointerEvents = PointerEventsMode::BoxOnly;
  view.props = props;
  ASSERT_TRUE(
      skia::mount(
          {surfaceId,
           3,
           {ShadowViewMutation::UpdateMutation(previous, view, surfaceId)},
           {}},
          projected));
  auto path = skia::gesturePath(surfaceId, surfaceId, linkPoint, 1);
  ASSERT_FALSE(path.empty());
  EXPECT_EQ(path.front(), view.tag);
}

TEST_F(SkiaParagraphTest, fontScalingChangesVisibleLinesAndAttachmentGeometry) {
  size_t previousCount = 0;
  Float previousTop = -1;
  for (Float scale : {1.f, 2.f}) {
    AttributedString text;
    AttributedString::Fragment body;
    body.string = "中文字号 👩🏽‍💻 text scaling";
    body.textAttributes.fontSize = 16;
    body.textAttributes.fontSizeMultiplier = scale;
    body.textAttributes.allowFontScaling = true;
    text.appendFragment(std::move(body));
    AttributedString::Fragment badge;
    badge.string = AttributedString::Fragment::AttachmentCharacter();
    badge.parentShadowView.layoutMetrics.frame.size = {12, 14};
    text.appendFragment(std::move(badge));

    LayoutConstraints constraints;
    constraints.maximumSize.width = 100;
    LinesMeasurements lines;
    auto measured = skia::measure(surfaceId, text, {}, constraints, &lines);
    ASSERT_TRUE(measured.has_value());
    ASSERT_EQ(measured->attachments.size(), 1);
    const auto& attachment = measured->attachments.front();
    EXPECT_FALSE(attachment.isClipped);
    EXPECT_GT(attachment.frame.origin.y, previousTop);
    EXPECT_GT(lines.size(), previousCount);
    EXPECT_FLOAT_EQ(attachment.frame.size.height, 14);
    EXPECT_LE(
        attachment.frame.origin.y + attachment.frame.size.height,
        measured->size.height);
    previousTop = attachment.frame.origin.y;
    previousCount = lines.size();
  }
}

TEST_F(SkiaParagraphTest, truncationKeepsInlineAttachmentIndicesStable) {
  AttributedString text;
  AttributedString::Fragment attachment;
  attachment.string = AttributedString::Fragment::AttachmentCharacter();
  attachment.parentShadowView.layoutMetrics.frame.size = {12, 14};
  text.appendFragment(AttributedString::Fragment(attachment));
  AttributedString::Fragment label;
  label.string = "👩🏽‍💻\n";
  text.appendFragment(std::move(label));
  text.appendFragment(std::move(attachment));
  ParagraphAttributes attributes;
  attributes.maximumNumberOfLines = 1;
  LayoutConstraints constraints;
  constraints.maximumSize.width = 160;
  LinesMeasurements lines;
  auto measured =
      skia::measure(surfaceId, text, attributes, constraints, &lines);
  ASSERT_TRUE(measured.has_value());
  ASSERT_EQ(lines.size(), 1);
  ASSERT_EQ(measured->attachments.size(), 2);
  EXPECT_FALSE(measured->attachments[0].isClipped);
  EXPECT_FLOAT_EQ(measured->attachments[0].frame.size.width, 12);
  EXPECT_TRUE(measured->attachments[1].isClipped);
}

} // namespace
} // namespace facebook::react
#endif
