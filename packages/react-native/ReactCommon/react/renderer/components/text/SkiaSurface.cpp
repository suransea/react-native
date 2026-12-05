/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#if defined(__ANDROID__) || \
    defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
#include "SkiaSurface.h"

#include <glog/logging.h>
#include <react/renderer/components/image/ImageShadowNode.h>
#include <react/renderer/components/scrollview/ScrollViewShadowNode.h>
#include <react/renderer/components/text/ParagraphShadowNode.h>
#include <react/renderer/components/view/TouchEventEmitter.h>
#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/components/view/ViewShadowNode.h>
// Match the release ABI of the Skia archives even in a debug RN build.
#define SK_RELEASE 1
#define SK_GANESH 1
#define SK_DISABLE_LEGACY_SHAPER_FACTORY 1
#include "include/core/SkBlendMode.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColorFilter.h"
#include "include/core/SkImage.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkRRect.h"
#include "include/core/SkSurface.h"
#include "modules/skparagraph/include/FontCollection.h"
#include "modules/skparagraph/include/Paragraph.h"
#include "modules/skparagraph/include/ParagraphBuilder.h"
#ifdef __ANDROID__
#include "SkiaAndroidFonts.h"
#include "include/ports/SkFontMgr_android.h"
#include "include/ports/SkFontScanner_FreeType.h"
#include "modules/skunicode/include/SkUnicode_icu.h"
#else
#include "include/ports/SkFontMgr_mac_ct.h"
#include "modules/skunicode/include/SkUnicode_libgrapheme.h"
#endif
#include <chrono>
#include <mutex>
#include <string_view>
#include <unordered_map>

namespace facebook::react::skia {
namespace {
namespace para = ::skia::textlayout;
SkColor color(const SharedColor& value, SkColor fallback) {
  return value ? SkColorSetARGB(
                     alphaFromColor(value),
                     redFromColor(value),
                     greenFromColor(value),
                     blueFromColor(value))
               : fallback;
}

SkColor textColor(const SharedColor& value, SkColor fallback, Float opacity) {
  const auto base = color(value, fallback);
  if (!std::isfinite(opacity))
    return base;
  const auto alpha =
      std::lround(SkColorGetA(base) * std::clamp(opacity, Float{0}, Float{1}));
  return SkColorSetA(base, alpha);
}

void setTextPaint(para::TextStyle& style, const TextAttributes& attributes) {
  const auto foreground =
      textColor(attributes.foregroundColor, SK_ColorBLACK, attributes.opacity);
  style.setColor(foreground);
  if (attributes.backgroundColor) {
    SkPaint background;
    background.setColor(textColor(
        attributes.backgroundColor, SK_ColorTRANSPARENT, attributes.opacity));
    style.setBackgroundPaint(background);
  }

  switch (attributes.textDecorationLineType.value_or(
      TextDecorationLineType::None)) {
    case TextDecorationLineType::None:
      return;
    case TextDecorationLineType::Underline:
      style.setDecoration(para::kUnderline);
      break;
    case TextDecorationLineType::Strikethrough:
      style.setDecoration(para::kLineThrough);
      break;
    case TextDecorationLineType::UnderlineStrikethrough:
      style.setDecoration(static_cast<para::TextDecoration>(
          para::kUnderline | para::kLineThrough));
      break;
  }
  style.setDecorationColor(
      attributes.textDecorationColor ? textColor(
                                           attributes.textDecorationColor,
                                           SK_ColorTRANSPARENT,
                                           attributes.opacity)
                                     : foreground);
  switch (attributes.textDecorationStyle.value_or(TextDecorationStyle::Solid)) {
    case TextDecorationStyle::Wavy:
      style.setDecorationStyle(para::kWavy);
      break;
    case TextDecorationStyle::Solid:
      style.setDecorationStyle(para::kSolid);
      break;
    case TextDecorationStyle::Double:
      style.setDecorationStyle(para::kDouble);
      break;
    case TextDecorationStyle::Dotted:
      style.setDecorationStyle(para::kDotted);
      break;
    case TextDecorationStyle::Dashed:
      style.setDecorationStyle(para::kDashed);
      break;
  }
}

float textScale(const TextAttributes& attributes) {
  return attributes.allowFontScaling.value_or(true) &&
          std::isfinite(attributes.fontSizeMultiplier)
      ? attributes.fontSizeMultiplier
      : 1.f;
}

void setUniformLineHeight(
    para::ParagraphStyle& style,
    const AttributedString& text) {
  const auto& fragments = text.getFragments();
  if (fragments.empty())
    return;
  const auto& first = fragments.front().textAttributes;
  const auto height = first.lineHeight * textScale(first);
  if (!std::isfinite(height) || height <= 0)
    return;
  for (const auto& fragment : fragments) {
    const auto& attributes = fragment.textAttributes;
    if (fragment.isAttachment() ||
        attributes.lineHeight * textScale(attributes) != height) {
      return;
    }
  }

  // Fallback faces can have different baselines. For a shared explicit line
  // height use one line box, so their ascents and descents cannot accumulate.
  const auto size =
      (std::isfinite(first.fontSize) && first.fontSize > 0 ? first.fontSize
                                                           : 14.f) *
      textScale(first);
  if (size <= 0)
    return;
  para::StrutStyle strut;
  strut.setFontFamilies({SkString(
      first.fontFamily.empty() ? "sans-serif" : first.fontFamily.c_str())});
  strut.setFontSize(size);
  strut.setHeight(height / size);
  strut.setHeightOverride(true);
  strut.setHalfLeading(true);
  strut.setStrutEnabled(true);
  strut.setForceStrutHeight(true);
  style.setStrutStyle(strut);
}

std::unique_ptr<para::Paragraph> layout(
    const AttributedString& text,
    float width,
    const ParagraphAttributes& attributes = {}) {
  // Paragraph layout has mutable font caches. Keep them local to each layout
  // thread.
#ifdef __ANDROID__
  thread_local auto systemFonts =
      SkFontMgr_New_Android(nullptr, SkFontScanner_Make_FreeType());
#endif
  thread_local auto fonts = [] {
    auto collection = sk_make_sp<para::FontCollection>();
#ifdef __ANDROID__
    collection->setDefaultFontManager(systemFonts);
#else
    collection->setDefaultFontManager(SkFontMgr_New_CoreText(nullptr));
#endif
    return collection;
  }();
#ifdef __ANDROID__
  AndroidFonts::prepare(text, *fonts, *systemFonts);
  thread_local auto unicode = SkUnicodes::ICU::Make();
#else
  thread_local auto unicode = SkUnicodes::Libgrapheme::Make();
#endif
  para::ParagraphStyle paragraphStyle;
  // Yoga supplies fractional dp widths after physical-pixel alignment.
  paragraphStyle.setApplyRoundingHack(false);
  if (attributes.maximumNumberOfLines > 0) {
    paragraphStyle.setMaxLines(attributes.maximumNumberOfLines);
    if (attributes.ellipsizeMode != EllipsizeMode::Clip)
      paragraphStyle.setEllipsis(u"…");
  }
  if (!text.getFragments().empty()) {
    const auto alignment = text.getFragments().front().textAttributes.alignment;
    if (alignment == TextAlignment::Center)
      paragraphStyle.setTextAlign(para::TextAlign::kCenter);
    if (alignment == TextAlignment::Right)
      paragraphStyle.setTextAlign(para::TextAlign::kRight);
    if (alignment == TextAlignment::Justified)
      paragraphStyle.setTextAlign(para::TextAlign::kJustify);
  }
  setUniformLineHeight(paragraphStyle, text);
  auto builder = para::ParagraphBuilder::make(paragraphStyle, fonts, unicode);
  for (const auto& fragment : text.getFragments()) {
    const auto& attributes = fragment.textAttributes;
    para::TextStyle style;
    const float fontSize =
        std::isfinite(attributes.fontSize) ? attributes.fontSize : 14;
    const float size = fontSize * textScale(attributes);
    if (fontSize > 0 && attributes.lineHeight > 0 &&
        std::isfinite(attributes.lineHeight)) {
      style.setHeight(attributes.lineHeight / fontSize);
      style.setHeightOverride(true);
      style.setHalfLeading(true);
    }
    style.setFontSize(size);
    if (!attributes.fontFamily.empty())
      style.setFontFamilies({SkString(attributes.fontFamily)});
    if (std::isfinite(attributes.letterSpacing))
      style.setLetterSpacing(attributes.letterSpacing);
    style.setFontStyle(SkFontStyle(
        static_cast<int>(attributes.fontWeight.value_or(FontWeight::Regular)),
        SkFontStyle::kNormal_Width,
        attributes.fontStyle == FontStyle::Italic
            ? SkFontStyle::kItalic_Slant
            : SkFontStyle::kUpright_Slant));
    setTextPaint(style, attributes);
    builder->pushStyle(style);
    if (fragment.isAttachment()) {
      // Align the bottom of inline attachments to the alphabetic baseline.
      auto size = fragment.parentShadowView.layoutMetrics.frame.size;
      builder->addPlaceholder(
          {SkDoubleToScalar(size.width),
           SkDoubleToScalar(size.height),
           para::PlaceholderAlignment::kBaseline,
           para::TextBaseline::kAlphabetic,
           SkDoubleToScalar(size.height)});
    } else {
      builder->addText(fragment.string.data(), fragment.string.size());
    }
    builder->pop();
  }
  auto paragraph = builder->Build();
  paragraph->layout(width);
  return paragraph;
}

struct ImageSubscription {
  CancelImage cancel;
  ~ImageSubscription() {
    if (cancel)
      cancel();
  }
};
std::atomic<uint64_t> nextRequest{1};

struct Node {
  sk_sp<SkImage> image;
  uint64_t request{};
  std::shared_ptr<ImageSubscription> subscription;
  ShadowView view;
  std::vector<Tag> children;
  std::unique_ptr<para::Paragraph> paragraph;
  Float paragraphWidth{};
  uint32_t revision{1};
  bool portal{};
  std::optional<float> animatedOpacity;
  std::optional<SkMatrix> animatedMatrix;
  Float offset{};
};
struct Hit {
  Tag tag{};
  SkMatrix pageToLocal = SkMatrix::I();
  SharedTouchEventEmitter emitter;
  Tag scrollTag{};
  bool embedded{};
};
using FrameClock = std::chrono::steady_clock;
struct Momentum {
  Tag tag{};
  Float velocity{}; // layout units per millisecond
  Float decay{}; // exponential decay coefficient per millisecond
  FrameClock::time_point lastFrame{};
  double eventTime{};
};
struct PlatformTree {
  std::unordered_map<Tag, ShadowView> views;
  std::unordered_map<Tag, std::vector<Tag>> children;
  std::vector<Tag> order;
};

struct CachedFrame {
  std::vector<int32_t> entries;
  std::vector<size_t> scrollEntries;
};

struct Surface {
  std::unordered_map<Tag, CachedFrame> frames;
  PlatformTree platformTree;
  Surface(std::function<void()> notify, LoadImage load)
      : invalidate(std::move(notify)), loadImage(std::move(load)) {}
  std::mutex mutex;
  std::unordered_map<Tag, Node> nodes;
  Hit active;
  Point start{};
  Float startOffset{};
  bool dragging{};
  bool suppressPress{};
  double lastMoveTime{};
  Point lastMove{};
  Float dragVelocity{};
  Momentum momentum;
  Tag animatedScrollTag{};
  Float targetOffset{};
  FrameClock::time_point lastAnimationFrame{};
  std::function<void()> invalidate;
  LoadImage loadImage;
};
std::mutex registryMutex;
std::unordered_map<SurfaceId, std::shared_ptr<Surface>> registry;

std::shared_ptr<Surface> find(SurfaceId id) {
  std::lock_guard lock(registryMutex);
  auto it = registry.find(id);
  return it == registry.end() ? nullptr : it->second;
}

const ImageState& imageState(const ShadowView& view) {
  return static_cast<const ImageShadowNode::ConcreteState&>(*view.state)
      .getData();
}

bool isImage(const ShadowView& view) {
  return view.componentHandle == ImageShadowNode::Handle();
}

bool isScroll(const ShadowView& v) {
  return v.componentHandle == ScrollViewShadowNode::Handle();
}

// The pager mounts pages in native holders. Modal children belong to a separate
// window.
bool hostsChildrenSeparately(const ShadowView& view) {
  if (!view.componentName)
    return false;
  std::string_view name(view.componentName);
  return name == "RNCViewPager" || name == "ModalHostView" ||
      name == "RCTModalHostView";
}

Size contentSize(const ShadowView& v) {
  if (!v.state)
    return {};
  return static_cast<const ScrollViewShadowNode::ConcreteState&>(*v.state)
      .getData()
      .getContentSize();
}

bool isHorizontal(const Node& node) {
  const auto direction = static_cast<const ScrollViewProps&>(*node.view.props)
                             .yogaStyle.flexDirection();
  return direction == yoga::FlexDirection::Row ||
      direction == yoga::FlexDirection::RowReverse;
}

Point scrollOffset(const Node& node) {
  return isHorizontal(node) ? Point{node.offset, 0} : Point{0, node.offset};
}

Float maxOffset(const Node& node) {
  auto content = contentSize(node.view);
  auto viewport = node.view.layoutMetrics.frame.size;
  return std::max(
      Float{0},
      isHorizontal(node) ? content.width - viewport.width
                         : content.height - viewport.height);
}

// Pressability checks page coordinates again on move. Keep the shadow scroll
// state in sync so a small movement after scrolling does not cancel the press.
void setScrollOffset(Node& node, Float offset) {
  if (node.offset == offset)
    return;
  node.offset = offset;
  auto state =
      std::static_pointer_cast<const ScrollViewShadowNode::ConcreteState>(
          node.view.state);
  if (!state)
    return;
  auto position = scrollOffset(node);
  state->updateState(
      [position](const ScrollViewState& current)
          -> std::shared_ptr<const ScrollViewState> {
        if (current.contentOffset == position)
          return nullptr;
        auto next = std::make_shared<ScrollViewState>(current);
        next->contentOffset = position;
        return next;
      });
}

ScrollEvent scrollMetrics(const Node& node, double milliseconds) {
  ScrollEvent metrics;
  metrics.contentOffset = scrollOffset(node);
  metrics.contentSize = contentSize(node.view);
  metrics.containerSize = node.view.layoutMetrics.frame.size;
  metrics.zoomScale = 1;
  metrics.timestamp = milliseconds / 1000;
  return metrics;
}

const ScrollViewEventEmitter& scrollEvents(const Node& node) {
  return static_cast<const ScrollViewEventEmitter&>(*node.view.eventEmitter);
}

void stopMomentum(Surface& surface) {
  auto it = surface.nodes.find(surface.momentum.tag);
  if (surface.momentum.tag && it != surface.nodes.end()) {
    scrollEvents(it->second)
        .onMomentumScrollEnd(
            scrollMetrics(it->second, surface.momentum.eventTime));
  }
  surface.momentum = {};
}

constexpr Float stopSpeed = 0.025f;

bool advanceMomentum(Surface& surface) {
  if (surface.animatedScrollTag) {
    auto it = surface.nodes.find(surface.animatedScrollTag);
    if (it != surface.nodes.end()) {
      auto& node = it->second;
      auto now = FrameClock::now();
      double ms = std::chrono::duration<double, std::milli>(
                      now - surface.lastAnimationFrame)
                      .count();
      surface.lastAnimationFrame = now;
      Float target =
          std::clamp(surface.targetOffset, Float{0}, maxOffset(node));
      auto next =
          node.offset + (target - node.offset) * (1 - std::exp(-ms / 65));
      setScrollOffset(node, std::abs(target - next) < .25f ? target : next);
      scrollEvents(node).onScroll(scrollMetrics(node, 0));
      if (node.offset != target)
        return true;
    }
    surface.animatedScrollTag = 0;
  }
  auto& motion = surface.momentum;
  if (!motion.tag)
    return false;
  auto& node = surface.nodes.at(motion.tag);
  auto now = FrameClock::now();
  auto elapsed =
      std::chrono::duration<double, std::milli>(now - motion.lastFrame).count();
  motion.lastFrame = now;
  motion.eventTime += elapsed;
  // Integrate velocity over actual elapsed time, independent of refresh rate.
  auto factor = std::exp(-motion.decay * elapsed);
  auto projected = node.offset + motion.velocity * (1 - factor) / motion.decay;
  setScrollOffset(
      node,
      std::clamp(static_cast<Float>(projected), Float{0}, maxOffset(node)));
  motion.velocity *= factor;
  scrollEvents(node).onScroll(scrollMetrics(node, motion.eventTime));
  if (std::abs(motion.velocity) <= stopSpeed || projected <= 0 ||
      projected >= maxOffset(node) ||
      !static_cast<const ScrollViewProps&>(*node.view.props).scrollEnabled) {
    stopMomentum(surface);
  }
  return motion.tag != 0;
}

void paint(Surface& surface, Tag tag, SkCanvas& canvas) {
  auto& node = surface.nodes.at(tag);
  const auto& v = node.view;
  SkAutoCanvasRestore restore(&canvas, true);
  if (v.props) {
    const auto& frame = v.layoutMetrics.frame;
    const auto* props = dynamic_cast<const ViewProps*>(v.props.get());
    if (!props || v.layoutMetrics.displayType == DisplayType::None)
      return;

    auto rect = SkRect::MakeWH(frame.size.width, frame.size.height);
    const bool clips = props->getClipsContentToBounds() || isImage(v);
    const auto border = props->resolveBorderMetrics(v.layoutMetrics);
    const auto& widths = border.borderWidths;
    bool hasBorder = isSceneNode(v) &&
        (widths.top > 0 || widths.bottom > 0 || widths.left > 0 ||
         widths.right > 0);
    if (props->backgroundColor || clips || hasBorder) {
      const auto& radii = border.borderRadii;
      SkVector corners[4];
      int i = 0;
      for (auto radius :
           {radii.topLeft, radii.topRight, radii.bottomRight, radii.bottomLeft})
        corners[i++].set(radius.horizontal, radius.vertical);
      SkRRect rounded;
      rounded.setRectRadii(rect, corners);
      if (props->backgroundColor) {
        SkPaint brush;
        brush.setAntiAlias(true);
        brush.setColor(color(props->backgroundColor, SK_ColorTRANSPARENT));
        canvas.drawRRect(rounded, brush);
      }
      if (hasBorder) {
        // Split the rounded border into sides along the corner diagonals.
        SkAutoCanvasRestore borderScope(&canvas, true);
        canvas.clipRRect(rounded, true);
        auto inner = SkRect::MakeLTRB(
            widths.left,
            widths.top,
            rect.right() - widths.right,
            rect.bottom() - widths.bottom);
        if (!inner.isEmpty()) {
          SkVector inside[4];
          Float dx[] = {widths.left, widths.right, widths.right, widths.left};
          Float dy[] = {widths.top, widths.top, widths.bottom, widths.bottom};
          for (int j = 0; j < 4; ++j) {
            inside[j].set(
                std::max<Float>(0, corners[j].x() - dx[j]),
                std::max<Float>(0, corners[j].y() - dy[j]));
          }
          SkRRect hole;
          hole.setRectRadii(inner, inside);
          canvas.clipRRect(hole, SkClipOp::kDifference, true);
        }
        const auto& colors = border.borderColors;
        if (colors.isUniform()) {
          canvas.drawColor(color(colors.top, SK_ColorBLACK));
        } else {
          SkPoint outer[4], inset[4];
          rect.toQuad(outer);
          inner.toQuad(inset);
          SkColor sides[] = {
              color(colors.top, SK_ColorBLACK),
              color(colors.right, SK_ColorBLACK),
              color(colors.bottom, SK_ColorBLACK),
              color(colors.left, SK_ColorBLACK)};
          SkPaint brush;
          for (int j = 0; j < 4; ++j) {
            int next = (j + 1) % 4;
            SkPoint side[] = {outer[j], outer[next], inset[next], inset[j]};
            brush.setColor(sides[j]);
            canvas.drawPath(SkPath::Polygon(side, true), brush);
          }
        }
      }
      if (clips) {
        if (rounded.isRect()) {
          canvas.clipRect(rect);
        } else {
          canvas.clipRRect(rounded, true);
        }
      }
    }
    if (node.image && !rect.isEmpty()) {
      const auto& imageProps = static_cast<const ImageProps&>(*v.props);
      const auto mode = imageProps.resizeMode;
      auto dst = rect;
      if (mode != ImageResizeMode::Stretch) {
        const float sx = rect.width() / node.image->width();
        const float sy = rect.height() / node.image->height();
        float scale = mode == ImageResizeMode::Cover ? std::max(sx, sy)
                                                     : std::min(sx, sy);
        if (mode == ImageResizeMode::Center)
          scale = std::min(scale, 1.f);
        const float w = node.image->width() * scale,
                    h = node.image->height() * scale;
        dst = SkRect::MakeXYWH(
            (rect.width() - w) / 2, (rect.height() - h) / 2, w, h);
      }
      SkPaint imagePaint;
      if (imageProps.tintColor) {
        imagePaint.setColorFilter(SkColorFilters::Blend(
            color(*imageProps.tintColor, SK_ColorTRANSPARENT),
            SkBlendMode::kSrcIn));
      }
      canvas.drawImageRect(
          node.image,
          dst,
          SkSamplingOptions(SkFilterMode::kLinear),
          &imagePaint);
    }
    if (v.componentHandle == ParagraphShadowNode::Handle() && v.state) {
      const auto& state =
          static_cast<const ParagraphShadowNode::ConcreteState&>(*v.state)
              .getData();
      auto content = v.layoutMetrics.getContentFrame();
      if (!node.paragraph || node.paragraphWidth != content.size.width) {
        node.paragraph = layout(
            state.attributedString,
            content.size.width,
            state.paragraphAttributes);
        node.paragraphWidth = content.size.width;
      }
      node.paragraph->paint(&canvas, content.origin.x, content.origin.y);
    }
  }
}

// Painting and hit testing share the same parent-relative transform.
SkMatrix localMatrix(const Node& node) {
  const auto& f = node.view.layoutMetrics.frame;
  auto matrix = SkMatrix::Translate(f.origin.x, f.origin.y);
  if (auto props = dynamic_cast<const ViewProps*>(node.view.props.get())) {
    const auto& m = props->transform.matrix;
    auto transform = node.animatedMatrix.value_or(SkMatrix::MakeAll(
        m[0], m[4], m[12], m[1], m[5], m[13], m[3], m[7], m[15]));
    matrix.preTranslate(f.size.width / 2, f.size.height / 2);
    matrix.preConcat(transform);
    matrix.preTranslate(-f.size.width / 2, -f.size.height / 2);
  }
  return matrix;
}

// One record per logical ancestor, from the touched leaf to its surface host.
void appendGestureTarget(
    std::vector<int32_t>* path,
    Tag tag,
    const Size& size,
    SkMatrix pageToLocal,
    float density) {
  if (!path)
    return;
  path->push_back(tag);
  path->push_back(static_cast<int32_t>(std::round(size.width * density)));
  path->push_back(static_cast<int32_t>(std::round(size.height * density)));
  pageToLocal.preScale(1 / density, 1 / density);
  pageToLocal.postScale(density, density);
  SkScalar values[9];
  pageToLocal.get9(values);
  for (float value : values) {
    int32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    path->push_back(bits);
  }
}

Hit hitTest(
    const Surface& surface,
    Tag tag,
    SkMatrix parent,
    Point page,
    Tag scrollTag = 0,
    std::vector<int32_t>* path = nullptr,
    float density = 1) {
  const auto& node = surface.nodes.at(tag);
  if (node.portal)
    return {};
  const auto& v = node.view;
  const auto& frame = v.layoutMetrics.frame;
  auto world = SkMatrix::Concat(parent, localMatrix(node));
  auto inverse = world.invert();
  if (!inverse)
    return {};
  auto point = inverse->mapPoint(SkPoint::Make(page.x, page.y));
  bool inside = point.x() >= 0 && point.y() >= 0 &&
      point.x() < frame.size.width && point.y() < frame.size.height;
  const auto* props = dynamic_cast<const ViewProps*>(v.props.get());
  if (props &&
      (props->pointerEvents == PointerEventsMode::None ||
       v.layoutMetrics.displayType == DisplayType::None ||
       (!inside && props->getClipsContentToBounds())))
    return {};
  auto childMatrix = world;
  if (isScroll(v)) {
    if (!inside)
      return {};
    const auto& scrollProps = static_cast<const ScrollViewProps&>(*props);
    if (scrollProps.scrollEnabled)
      scrollTag = tag;
    auto offset = scrollOffset(node);
    childMatrix.preTranslate(-offset.x, -offset.y);
  }
  if (!hostsChildrenSeparately(v) &&
      (!props || props->pointerEvents != PointerEventsMode::BoxOnly)) {
    for (auto it = node.children.rbegin(); it != node.children.rend(); ++it) {
      auto hit =
          hitTest(surface, *it, childMatrix, page, scrollTag, path, density);
      if (hit.emitter || hit.embedded) {
        if (hit.emitter)
          appendGestureTarget(path, tag, frame.size, *inverse, density);
        return hit;
      }
    }
  }
  if (inside && props && props->pointerEvents != PointerEventsMode::BoxNone) {
    if (!isSceneNode(v))
      return {tag, *inverse, {}, 0, true};
    if (node.paragraph && v.state &&
        v.componentHandle == ParagraphShadowNode::Handle()) {
      auto content = v.layoutMetrics.getContentFrame();
      float x = point.x() - content.origin.x;
      float y = point.y() - content.origin.y;
      para::Paragraph::GlyphClusterInfo cluster;
      if (node.paragraph->getClosestGlyphClusterAt(x, y, &cluster) &&
          cluster.fBounds.contains(x, y)) {
        auto index = cluster.fClusterTextRange.start;
        const auto& text =
            static_cast<const ParagraphShadowNode::ConcreteState&>(*v.state)
                .getData()
                .attributedString;
        for (const auto& fragment : text.getFragments()) {
          if (index < fragment.string.size()) {
            const auto& span = fragment.parentShadowView;
            if (auto emitter =
                    std::dynamic_pointer_cast<const TouchEventEmitter>(
                        span.eventEmitter)) {
              if (span.tag != tag)
                appendGestureTarget(
                    path, span.tag, frame.size, *inverse, density);
              appendGestureTarget(path, tag, frame.size, *inverse, density);
              return {span.tag, *inverse, std::move(emitter), scrollTag};
            }
            break;
          }
          index -= fragment.string.size();
        }
      }
    }
    auto emitter =
        std::dynamic_pointer_cast<const TouchEventEmitter>(v.eventEmitter);
    if (emitter)
      appendGestureTarget(path, tag, frame.size, *inverse, density);
    return {tag, *inverse, std::move(emitter), scrollTag};
  }
  return {};
}
} // namespace

std::vector<int32_t>
gesturePath(SurfaceId id, Tag host, Point page, float density) {
  auto s = find(id);
  if (!s || density <= 0)
    return {};
  std::lock_guard lock(s->mutex);
  auto root = s->nodes.find(host);
  if (root == s->nodes.end())
    return {};
  std::vector<int32_t> path;
  for (auto it = root->second.children.rbegin();
       it != root->second.children.rend();
       ++it) {
    auto hit = hitTest(*s, *it, SkMatrix::I(), page, 0, &path, density);
    if (hit.emitter || hit.embedded)
      break;
  }
  return path;
}

void attach(SurfaceId id, std::function<void()> invalidate, LoadImage load) {
  auto surface =
      std::make_shared<Surface>(std::move(invalidate), std::move(load));
  surface->nodes.try_emplace(id);
  std::lock_guard lock(registryMutex);
  registry[id] = std::move(surface);
}
void detach(SurfaceId id) {
  decltype(registry)::node_type retired;
  {
    std::lock_guard lock(registryMutex);
    retired = registry.extract(id);
  }
}
bool contains(SurfaceId id) {
  return bool(find(id));
}

std::optional<TextMeasurement> measure(
    SurfaceId id,
    const AttributedString& text,
    const ParagraphAttributes& attributes,
    const LayoutConstraints& constraints) {
  if (!contains(id))
    return std::nullopt;
  auto paragraph = layout(text, constraints.maximumSize.width, attributes);
  TextMeasurement result;
  result.size = constraints.clamp(
      {std::ceil(paragraph->getMaxIntrinsicWidth()),
       std::ceil(paragraph->getHeight())});
  // Keep attachment indices stable when a line limit truncates the paragraph.
  auto boxes = paragraph->getRectsForPlaceholders();
  for (const auto& fragment : text.getFragments()) {
    if (!fragment.isAttachment())
      continue;
    size_t index = result.attachments.size();
    if (index < boxes.size() && !boxes[index].rect.isEmpty()) {
      auto rect = boxes[index].rect;
      result.attachments.push_back(
          {{{rect.left(), rect.top()}, {rect.width(), rect.height()}}, false});
    } else {
      result.attachments.push_back({{}, true});
    }
  }
  return result;
}

Float baseline(const AttributedString& text, Float width) {
  return layout(text, width)->getAlphabeticBaseline();
}

void completeImage(
    SurfaceId id,
    Tag tag,
    uint64_t request,
    const void* rgba,
    int width,
    int height,
    size_t stride) {
  auto surface = find(id);
  if (!surface)
    return;
  auto image = rgba
      ? SkImages::RasterFromPixmapCopy(SkPixmap(
            SkImageInfo::Make(
                width, height, kRGBA_8888_SkColorType, kPremul_SkAlphaType),
            rgba,
            stride))
      : nullptr;
  {
    std::lock_guard lock(surface->mutex);
    auto it = surface->nodes.find(tag);
    if (it == surface->nodes.end() || it->second.request != request)
      return;
    auto& node = it->second;
    surface->frames.clear();
    node.image = image;
    ++node.revision;
    const auto& emitter =
        static_cast<const ImageEventEmitter&>(*node.view.eventEmitter);
    if (image) {
      auto source = imageState(node.view).getImageSource();
      source.size = {static_cast<Float>(width), static_cast<Float>(height)};
      source.scale = 1;
      emitter.onLoad(source);
    } else {
      emitter.onError(ImageErrorInfo{.error = "Image could not be loaded"});
    }
    emitter.onLoadEnd();
  }
  surface->invalidate();
}

bool isSceneNode(const ShadowView& view) {
  return view.componentHandle == ViewShadowNode::Handle() ||
      view.componentHandle == ParagraphShadowNode::Handle() || isScroll(view) ||
      isImage(view);
}

Props::Shared virtualProps(SurfaceId id, Tag tag) {
  auto surface = find(id);
  if (!surface)
    return {};
  std::lock_guard lock(surface->mutex);
  auto node = surface->nodes.find(tag);
  if (node == surface->nodes.end() || !isSceneNode(node->second.view) ||
      surface->platformTree.views.count(tag))
    return {};
  return node->second.view.props;
}

bool setVirtualProps(SurfaceId id, Tag tag, Props::Shared props) {
  auto surface = find(id);
  if (!surface || !props)
    return false;
  {
    std::lock_guard lock(surface->mutex);
    auto node = surface->nodes.find(tag);
    if (node == surface->nodes.end() || !isSceneNode(node->second.view) ||
        surface->platformTree.views.count(tag))
      return false;
    node->second.view.props = std::move(props);
    ++node->second.revision;
    surface->frames.clear();
  }
  surface->invalidate();
  return true;
}

namespace {
// Fabric layout is relative to the logical parent. Android only receives the
// embedded nodes, so accumulate intermediate scene offsets up to the native
// parent.
void project(
    const Surface& surface,
    Tag tag,
    Tag parent,
    Point offset,
    PlatformTree& tree,
    bool requiresNativeHost = false) {
  const auto& node = surface.nodes.at(tag);
  auto view = node.view;
  offset.x += view.layoutMetrics.frame.origin.x;
  offset.y += view.layoutMetrics.frame.origin.y;
  if (requiresNativeHost || !isSceneNode(view)) {
    view.layoutMetrics.frame.origin = offset;
    tree.order.push_back(tag);
    tree.children[parent].push_back(tag);
    tree.views.emplace(tag, view);
    parent = tag;
    offset = {};
  }
  if (isScroll(view))
    offset -= scrollOffset(node);
  bool nativeChildren = hostsChildrenSeparately(view);
#ifndef __ANDROID__
  // UIKit containers can move a mounted child into a separate view controller
  // or window. Preserve that child's subtree so it remains visible outside the
  // surface layer.
  nativeChildren |= requiresNativeHost;
#endif
  for (Tag child : node.children)
    project(surface, child, parent, offset, tree, nativeChildren);
}

void diffPlatformTree(
    const PlatformTree& old,
    const PlatformTree& next,
    ShadowViewMutationList& mutations) {
  // Preserve unaffected siblings (notably focused input) when a native island
  // moves.
  for (auto it = old.order.rbegin(); it != old.order.rend(); ++it) {
    auto before = old.children.find(*it);
    if (before == old.children.end())
      continue;
    auto after = next.children.find(*it);
    const auto& siblings = before->second;
    size_t prefix = 0;
    if (after != next.children.end()) {
      while (prefix < siblings.size() && prefix < after->second.size() &&
             siblings[prefix] == after->second[prefix])
        ++prefix;
    }
    for (size_t i = siblings.size(); i > prefix; --i) {
      mutations.push_back(ShadowViewMutation::RemoveMutation(
          old.views.at(*it), old.views.at(siblings[i - 1]), i - 1));
    }
  }
  for (Tag tag : old.order) {
    if (!next.views.count(tag))
      mutations.push_back(
          ShadowViewMutation::DeleteMutation(old.views.at(tag)));
  }
  for (Tag tag : next.order) {
    if (!old.views.count(tag))
      mutations.push_back(
          ShadowViewMutation::CreateMutation(next.views.at(tag)));
  }
#ifdef __ANDROID__
  for (Tag parent : next.order) {
#else
  // UIKit containers may select their initial child in willMoveToSuperview.
  // Attach each parent's children before attaching the parent to its own owner.
  for (auto it = next.order.rbegin(); it != next.order.rend(); ++it) {
    Tag parent = *it;
#endif
    auto after = next.children.find(parent);
    if (after == next.children.end())
      continue;
    auto before = old.children.find(parent);
    bool reordered = false;
    for (size_t i = 0; i < after->second.size(); ++i) {
      Tag tag = after->second[i];
      const auto& child = next.views.at(tag);
      reordered |= before == old.children.end() || i >= before->second.size() ||
          before->second[i] != tag;
      if (reordered) {
        mutations.push_back(ShadowViewMutation::InsertMutation(
            next.views.at(parent), child, i));
      }
      auto previous = old.views.find(tag);
      if (previous != old.views.end() && previous->second != child) {
        mutations.push_back(ShadowViewMutation::UpdateMutation(
            previous->second, child, next.views.at(parent)));
      }
    }
  }
}
} // namespace

// Position actual platform children in their nearest native parent's
// coordinates. Clip in surface coordinates first, then convert to the
// child-local clip rect.
namespace {
void collectGeometry(
    const Surface& s,
    Tag tag,
    Point origin,
    Point nativeOrigin,
    SkRect clip,
    std::vector<SkRRect>& roundedClips,
    bool virtualParent,
    float density,
    std::vector<int32_t>& out) {
  const auto& n = s.nodes.at(tag);
  const auto& v = n.view;
  const auto& f = v.layoutMetrics.frame;
  origin.x += f.origin.x;
  origin.y += f.origin.y;
  auto bounds =
      SkRect::MakeXYWH(origin.x, origin.y, f.size.width, f.size.height);
  bool scene = isSceneNode(v);
  if (!scene && virtualParent) {
    auto visible = bounds;
    if (!visible.intersect(clip) ||
        v.layoutMetrics.displayType == DisplayType::None)
      visible.setEmpty();
    bool full = visible == bounds;
    auto px = [density](float x) {
      return static_cast<int>(std::round(x * density));
    };
    auto local = visible;
    if (!local.isEmpty())
      local.offset(-origin.x, -origin.y);
    // Only send ancestor clips that intersect the visible part of the child.
    out.insert(
        out.end(),
        {tag,
         px(origin.x - nativeOrigin.x),
         px(origin.y - nativeOrigin.y),
         full ? -1 : px(local.left()),
         px(local.top()),
         px(local.right()),
         px(local.bottom()),
         0});
    const size_t countIndex = out.size() - 1;
    for (const auto& rounded : roundedClips) {
      if (visible.isEmpty() || rounded.contains(visible))
        continue;
      const auto& r = rounded.rect();
      out.insert(
          out.end(),
          {px(r.left() - origin.x),
           px(r.top() - origin.y),
           px(r.right() - origin.x),
           px(r.bottom() - origin.y)});
      for (auto corner :
           {SkRRect::kUpperLeft_Corner,
            SkRRect::kUpperRight_Corner,
            SkRRect::kLowerRight_Corner,
            SkRRect::kLowerLeft_Corner}) {
        out.push_back(px(rounded.radii(corner).x()));
      }
      ++out[countIndex];
    }
  }
  auto props = dynamic_cast<const ViewProps*>(v.props.get());
  if (v.layoutMetrics.displayType == DisplayType::None ||
      ((isScroll(v) || (props && props->getClipsContentToBounds())) &&
       !clip.intersect(bounds))) {
    clip.setEmpty();
  }
  bool pushed = false;
  if (scene && props && props->getClipsContentToBounds() && !clip.isEmpty()) {
    auto radii = props->resolveBorderMetrics(v.layoutMetrics).borderRadii;
    SkVector corners[] = {
        {radii.topLeft.horizontal, radii.topLeft.vertical},
        {radii.topRight.horizontal, radii.topRight.vertical},
        {radii.bottomRight.horizontal, radii.bottomRight.vertical},
        {radii.bottomLeft.horizontal, radii.bottomLeft.vertical}};
    SkRRect rounded;
    rounded.setRectRadii(bounds, corners);
    if (!rounded.isRect()) {
      roundedClips.push_back(rounded);
      pushed = true;
    }
  }
  if (hostsChildrenSeparately(v)) {
    // The native parent positions each host. Its descendants use host-local
    // bounds.
    for (Tag pageTag : n.children) {
      const auto& page = s.nodes.at(pageTag);
      const auto size = page.view.layoutMetrics.frame.size;
      std::vector<SkRRect> pageClips;
      for (Tag child : page.children) {
        collectGeometry(
            s,
            child,
            {},
            {},
            SkRect::MakeWH(size.width, size.height),
            pageClips,
            true,
            density,
            out);
      }
    }
    if (pushed)
      roundedClips.pop_back();
    return;
  }
  if (!scene)
    nativeOrigin = origin;
  if (isScroll(v))
    origin -= scrollOffset(n);
  for (Tag child : n.children) {
    collectGeometry(
        s,
        child,
        origin,
        nativeOrigin,
        clip,
        roundedClips,
        scene,
        density,
        out);
  }
  if (pushed)
    roundedClips.pop_back();
}
} // namespace

std::vector<int32_t> platformGeometry(SurfaceId id, float density) {
  std::vector<int32_t> result;
  std::vector<SkRRect> roundedClips;
  if (auto s = find(id)) {
    std::lock_guard lock(s->mutex);
    for (Tag child : s->nodes.at(id).children)
      collectGeometry(
          *s,
          child,
          {},
          {},
          SkRect::MakeLTRB(
              -SK_ScalarMax, -SK_ScalarMax, SK_ScalarMax, SK_ScalarMax),
          roundedClips,
          true,
          density,
          result);
  }
  return result;
}

bool scrollTo(SurfaceId id, Tag tag, Point position, bool end, bool animated) {
  auto s = find(id);
  if (!s)
    return false;
  {
    std::lock_guard lock(s->mutex);
    auto it = s->nodes.find(tag);
    if (it == s->nodes.end() || !isScroll(it->second.view))
      return false;
    auto& n = it->second;
    stopMomentum(*s);
    auto requested = isHorizontal(n) ? position.x : position.y;
    auto target =
        end ? maxOffset(n) : std::clamp(requested, Float{0}, maxOffset(n));
    s->animatedScrollTag = 0;
    if (animated && n.offset != target) {
      s->animatedScrollTag = tag;
      s->targetOffset = target;
      s->lastAnimationFrame = FrameClock::now();
    } else if (n.offset != target) {
      setScrollOffset(n, target);
      scrollEvents(n).onScroll(scrollMetrics(n, 0));
    }
  }
  s->invalidate();
  return true;
}

bool mount(
    const MountingTransaction& transaction,
    ShadowViewMutationList& platformMutations) {
  auto surface = find(transaction.getSurfaceId());
  if (!surface)
    return false;
  std::vector<std::function<void()>> starts;
  std::vector<std::shared_ptr<ImageSubscription>> retired;
  {
    std::lock_guard lock(surface->mutex);
    surface->frames.clear();
    for (const auto& m : transaction.getMutations()) {
      if (m.mutatedViewIsVirtual())
        continue;
      const auto& v = m.newChildShadowView;
      switch (m.type) {
        case ShadowViewMutation::Create:
          surface->nodes[v.tag].view = v;
          break;
        case ShadowViewMutation::Update: {
          auto& node = surface->nodes.at(v.tag);
          if (node.view.state != v.state)
            node.paragraph.reset();
          if (auto old =
                  dynamic_cast<const ViewProps*>(node.view.props.get())) {
            if (auto next = dynamic_cast<const ViewProps*>(v.props.get())) {
              if (old->transform != next->transform)
                node.animatedMatrix.reset();
              if (old->opacity != next->opacity)
                node.animatedOpacity.reset();
            }
          }
          ++node.revision;
          node.view = v;
          if (v.tag == transaction.getSurfaceId())
            platformMutations.push_back(m);
          if (isScroll(v)) {
            setScrollOffset(
                node, std::clamp(node.offset, Float{0}, maxOffset(node)));
          }
          break;
        }
        case ShadowViewMutation::Insert: {
          auto& children = surface->nodes.at(m.parentTag).children;
          children.insert(children.begin() + m.index, v.tag);
          break;
        }
        case ShadowViewMutation::Remove: {
          auto& children = surface->nodes.at(m.parentTag).children;
          children.erase(children.begin() + m.index);
          break;
        }
        case ShadowViewMutation::Delete:
          if (surface->momentum.tag == m.oldChildShadowView.tag)
            stopMomentum(*surface);
          if (surface->active.tag == m.oldChildShadowView.tag ||
              surface->active.scrollTag == m.oldChildShadowView.tag)
            surface->active = {};
          retired.push_back(std::move(
              surface->nodes.at(m.oldChildShadowView.tag).subscription));
          surface->nodes.erase(m.oldChildShadowView.tag);
          break;
      }
      if ((m.type == ShadowViewMutation::Create ||
           m.type == ShadowViewMutation::Update) &&
          isImage(v) && v.state && m.oldChildShadowView.state != v.state) {
        auto& node = surface->nodes.at(v.tag);
        retired.push_back(std::move(node.subscription));
        node.image.reset();
        node.request = nextRequest++;
        if (!imageState(v).getImageSource().uri.empty()) {
          node.subscription = std::make_shared<ImageSubscription>();
          auto weak = std::weak_ptr<ImageSubscription>(node.subscription);
          starts.emplace_back([surface, weak, v, request = node.request] {
            if (auto subscription = weak.lock()) {
              static_cast<const ImageEventEmitter&>(*v.eventEmitter)
                  .onLoadStart();
              subscription->cancel = surface->loadImage(v, request);
            }
          });
        }
      }
    }
    const Tag root = transaction.getSurfaceId();
    PlatformTree next;
    ShadowView rootView;
    rootView.tag = root;
    rootView.surfaceId = root;
    next.views.emplace(root, rootView);
    next.order.push_back(root);
    if (surface->platformTree.order.empty())
      surface->platformTree = next;
    for (Tag child : surface->nodes.at(root).children)
      project(*surface, child, root, {}, next);
    diffPlatformTree(surface->platformTree, next, platformMutations);
    surface->platformTree = std::move(next);
  }
  retired.clear();
  for (auto& start : starts)
    start();
  surface->invalidate();
  return true;
}

namespace {
// Emit entries in Fabric paint order. Draw an embedded subtree once.
bool hasSceneChild(const Surface& s, const Node& n) {
  for (auto tag : n.children) {
    const auto& child = s.nodes.at(tag);
    if (isSceneNode(child.view) || hasSceneChild(s, child))
      return true;
  }
  return false;
}

void appendFrame(const Surface& s, Tag tag, std::vector<int32_t>& out) {
  const auto& n = s.nodes.at(tag);
  if (n.portal)
    return;
  const auto& v = n.view;
  auto props = dynamic_cast<const ViewProps*>(v.props.get());
  if (v.layoutMetrics.displayType == DisplayType::None)
    return;
  auto alpha = n.animatedOpacity.value_or(props ? props->opacity : 1.f);
  auto frame = v.layoutMetrics.frame;
  auto border =
      props ? props->resolveBorderMetrics(v.layoutMetrics) : BorderMetrics{};
  const auto& w = border.borderWidths;
  bool leaf = v.props && !isSceneNode(v) &&
      (hostsChildrenSeparately(v) || !hasSceneChild(s, n));
  bool ink = props &&
      (props->backgroundColor || w.left || w.top || w.right || w.bottom ||
       n.image || v.componentHandle == ParagraphShadowNode::Handle());
  int mode = leaf ? 2 : (ink && isSceneNode(v) ? 1 : 0);
  int32_t payload = static_cast<int32_t>(n.revision);
  // Solid fills can be recorded directly in the hardware canvas display list.
#ifdef __ANDROID__
  if (mode == 1 && !n.image &&
      v.componentHandle != ParagraphShadowNode::Handle() && !w.left && !w.top &&
      !w.right && !w.bottom) {
    payload = static_cast<int32_t>(
        color(props->backgroundColor, SK_ColorTRANSPARENT));
    mode = SkColorGetA(static_cast<SkColor>(payload)) ? 3 : 0;
  }
#endif
  // Store the end offset so the host can skip a clipped subtree.
  size_t start = out.size();
  out.insert(
      out.end(),
      {0,
       tag,
       mode,
       payload,
       props &&
           (props->getClipsContentToBounds() || isScroll(v) || isImage(v))});
  auto put = [&](float f) {
    int32_t bits;
    memcpy(&bits, &f, sizeof(bits));
    out.push_back(bits);
  };
  auto offset = isScroll(v) ? scrollOffset(n) : Point{};
  put(frame.size.width);
  put(frame.size.height);
  put(alpha);
  put(offset.x);
  put(offset.y);
  const auto& r = border.borderRadii;
  put(r.topLeft.horizontal);
  put(r.topRight.horizontal);
  put(r.bottomRight.horizontal);
  put(r.bottomLeft.horizontal);
  auto matrix = localMatrix(n);
  for (int i = 0; i < 9; ++i)
    put(matrix[i]);
  if (!leaf)
    for (auto child : n.children)
      appendFrame(s, child, out);
  out[start] = static_cast<int32_t>(out.size());
}
} // namespace

namespace {
bool isActionable(const ViewProps& props) {
#ifdef __ANDROID__
  if (props.focusable)
    return true;
#endif
  const auto roles = AccessibilityTraits::Button | AccessibilityTraits::Link;
  return props.onAccessibilityTap ||
      (props.accessibilityTraits & roles) != AccessibilityTraits::None ||
      props.events.bits.test(
          static_cast<size_t>(ViewEvents::Offset::ResponderRelease));
}
std::string readableLabel(const Surface& surface, const Node& node) {
  auto props = dynamic_cast<const ViewProps*>(node.view.props.get());
  if (!props || props->accessibilityElementsHidden ||
      props->importantForAccessibility ==
          ImportantForAccessibility::NoHideDescendants ||
      node.view.layoutMetrics.displayType == DisplayType::None || node.portal)
    return {};
  if (!props->accessibilityLabel.empty())
    return props->accessibilityLabel;
  if (node.view.componentHandle == ParagraphShadowNode::Handle() &&
      node.view.state) {
    const auto& text =
        static_cast<const ParagraphShadowNode::ConcreteState&>(*node.view.state)
            .getData()
            .attributedString;
    std::string label;
    for (const auto& fragment : text.getFragments()) {
      if (!fragment.isAttachment())
        label += fragment.string;
    }
    return label;
  }
  std::string label;
  for (auto child : node.children) {
    auto part = readableLabel(surface, surface.nodes.at(child));
    if (part.empty())
      continue;
    if (!label.empty())
      label += " ";
    label += part;
  }
  return label;
}

void collectSemantics(
    const Surface& surface,
    Tag tag,
    SkMatrix matrix,
    SkRect clip,
    bool grouped,
    std::vector<SemanticsNode>& out) {
  const auto& node = surface.nodes.at(tag);
  const auto& v = node.view;
  auto props = dynamic_cast<const ViewProps*>(v.props.get());
  if (!props || node.portal || hostsChildrenSeparately(v) ||
      v.layoutMetrics.displayType == DisplayType::None ||
      node.animatedOpacity.value_or(props->opacity) <= 0 ||
      props->accessibilityElementsHidden ||
      props->importantForAccessibility ==
          ImportantForAccessibility::NoHideDescendants)
    return;
  matrix.preConcat(localMatrix(node));
  auto size = v.layoutMetrics.frame.size;
  auto bounds = matrix.mapRect(SkRect::MakeWH(size.width, size.height));
  auto visible = bounds;
  bool inClip = visible.intersect(clip);
  if (props->getClipsContentToBounds() || isScroll(v)) {
    if (!inClip)
      return;
    clip = visible;
  }
  bool paragraph = v.componentHandle == ParagraphShadowNode::Handle();
  bool actionable = isActionable(*props);
  bool scroll = isScroll(v) &&
      static_cast<const ScrollViewProps&>(*props).scrollEnabled &&
      maxOffset(node) > 0;
  bool semanticGroup = props->accessible || actionable;
  if (inClip && isSceneNode(v) &&
      props->importantForAccessibility != ImportantForAccessibility::No &&
      (actionable || scroll ||
       (!grouped &&
        (paragraph || semanticGroup || !props->accessibilityLabel.empty() ||
         !props->accessibilityRole.empty() ||
         props->importantForAccessibility ==
             ImportantForAccessibility::Yes)))) {
    const auto state = props->accessibilityState.value_or(AccessibilityState{});
    int flags = (paragraph ? Text : 0) | (actionable ? Clickable : 0) |
        (state.disabled ? Disabled : 0) | (state.selected ? Selected : 0) |
        (state.checked != AccessibilityState::None ? Checkable : 0) |
        (state.checked == AccessibilityState::Checked ? Checked : 0);
    if (scroll && node.offset < maxOffset(node))
      flags |= ScrollForward;
    if (scroll && node.offset > 0)
      flags |= ScrollBackward;
    auto label = scroll && !semanticGroup ? props->accessibilityLabel
                                          : readableLabel(surface, node);
    if (!label.empty() || actionable || scroll) {
      out.push_back(
          {tag,
           {{visible.left(), visible.top()},
            {visible.width(), visible.height()}},
           std::move(label),
           props->accessibilityRole,
           flags,
           props->accessibilityHint,
           props->testId,
           props->accessibilityTraits});
    }
  }
  if (isScroll(v)) {
    auto offset = scrollOffset(node);
    matrix.preTranslate(-offset.x, -offset.y);
  }
  for (auto child : node.children)
    collectSemantics(
        surface, child, matrix, clip, grouped || semanticGroup, out);
}
} // namespace

#ifdef __ANDROID__
void registerFonts() {
  AndroidFonts::registerNatives();
}
#endif

std::vector<SemanticsNode> semantics(SurfaceId id, Tag host) {
  std::vector<SemanticsNode> out;
  if (auto s = find(id)) {
    std::lock_guard lock(s->mutex);
    auto it = s->nodes.find(host);
    if (it == s->nodes.end())
      return out;
    for (auto tag : it->second.children)
      collectSemantics(
          *s,
          tag,
          SkMatrix::I(),
          SkRect::MakeLTRB(
              -SK_ScalarMax, -SK_ScalarMax, SK_ScalarMax, SK_ScalarMax),
          false,
          out);
  }
  return out;
}

bool performSemanticAction(SurfaceId id, Tag tag, int action) {
  auto s = find(id);
  if (!s)
    return false;
  SharedViewEventEmitter emitter;
  bool tap = false;
  Point position{};
  {
    std::lock_guard lock(s->mutex);
    auto it = s->nodes.find(tag);
    if (it == s->nodes.end())
      return false;
    const auto& n = it->second;
    auto props = dynamic_cast<const ViewProps*>(n.view.props.get());
    if (!props ||
        (props->accessibilityState && props->accessibilityState->disabled))
      return false;
    if (action == Clickable) {
      if (!isActionable(*props))
        return false;
      emitter = std::dynamic_pointer_cast<const ViewEventEmitter>(
          n.view.eventEmitter);
      if (!emitter)
        return false;
      tap = props->onAccessibilityTap;
    } else {
      if (!isScroll(n.view) ||
          !static_cast<const ScrollViewProps&>(*props).scrollEnabled ||
          (action != ScrollForward && action != ScrollBackward))
        return false;
      auto size = n.view.layoutMetrics.frame.size;
      auto distance = isHorizontal(n) ? size.width : size.height;
      auto target = std::clamp(
          n.offset + (action == ScrollForward ? distance : -distance),
          Float{0},
          maxOffset(n));
      if (target == n.offset)
        return false;
      position = isHorizontal(n) ? Point{target, 0} : Point{0, target};
    }
  }
  if (!emitter)
    return scrollTo(id, tag, position, false, true);
  if (tap)
    emitter->onAccessibilityTap();
  else
    emitter->dispatchEvent("click");
  return true;
}

bool setPortal(SurfaceId id, Tag tag, bool redirected) {
  auto s = find(id);
  if (!s)
    return false;
  std::lock_guard lock(s->mutex);
  auto it = s->nodes.find(tag);
  if (it == s->nodes.end())
    return false;
  if (it->second.portal != redirected)
    s->frames.clear();
  it->second.portal = redirected;
  return redirected;
}

std::vector<int32_t> frame(SurfaceId id, Tag host) {
  auto s = find(id);
  if (!s)
    return {};
  std::lock_guard lock(s->mutex);
  const bool animating = advanceMomentum(*s);
  auto it = s->nodes.find(host);
  if (it == s->nodes.end())
    return {};
  auto& cached = s->frames[host];
  if (cached.entries.empty()) {
    cached.entries.push_back(0);
    for (auto child : it->second.children)
      appendFrame(*s, child, cached.entries);
    constexpr size_t headerSize = 23;
    for (size_t i = 1; i < cached.entries.size(); i += headerSize) {
      const auto& node = s->nodes.at(cached.entries[i + 1]);
      if (isScroll(node.view))
        cached.scrollEntries.push_back(i);
    }
  }
  cached.entries.front() = animating ? 1 : 0;
  for (size_t i : cached.scrollEntries) {
    const auto& node = s->nodes.at(cached.entries[i + 1]);
    const auto offset = scrollOffset(node);
    float x = offset.x, y = offset.y;
    std::memcpy(&cached.entries[i + 8], &x, sizeof(x));
    std::memcpy(&cached.entries[i + 9], &y, sizeof(y));
  }
  return cached.entries;
}

bool updateAnimated(Tag tag, float opacity, const float* matrix) {
  std::shared_ptr<Surface> changed;
  {
    std::lock_guard registryLock(registryMutex);
    for (const auto& entry : registry) {
      auto& s = *entry.second;
      std::lock_guard lock(s.mutex);
      auto it = s.nodes.find(tag);
      if (it == s.nodes.end() || !isSceneNode(it->second.view))
        continue;
      if (std::isfinite(opacity))
        it->second.animatedOpacity = opacity;
      if (matrix)
        it->second.animatedMatrix = SkMatrix::MakeAll(
            matrix[0],
            matrix[4],
            matrix[12],
            matrix[1],
            matrix[5],
            matrix[13],
            matrix[3],
            matrix[7],
            matrix[15]);
      s.frames.clear();
      changed = entry.second;
      break;
    }
  }
  if (changed)
    changed->invalidate();
  return changed != nullptr;
}

bool rasterNode(
    SurfaceId id,
    Tag tag,
    int revision,
    void* rgba,
    int width,
    int height,
    size_t rowBytes,
    float scale,
    int left,
    int top) {
  auto s = find(id);
  if (!s)
    return false;
  std::lock_guard lock(s->mutex);
  auto it = s->nodes.find(tag);
  if (it == s->nodes.end() || static_cast<int>(it->second.revision) != revision)
    return false;
  auto target = SkSurfaces::WrapPixels(
      SkImageInfo::Make(
          width, height, kRGBA_8888_SkColorType, kPremul_SkAlphaType),
      rgba,
      rowBytes);
  if (!target)
    return false;
  auto canvas = target->getCanvas();
  canvas->clear(SK_ColorTRANSPARENT);
  canvas->translate(-left, -top);
  canvas->scale(scale, scale);
  paint(*s, tag, *canvas);
  return true;
}

TouchResult touch(
    SurfaceId id,
    Tag host,
    TouchPhase phase,
    Point page,
    Point screen,
    double milliseconds) {
  auto surface = find(id);
  if (!surface)
    return TouchResult::Ignored;
  Hit hit;
  SharedEventEmitter scrollEmitter;
  ScrollEvent metrics;
  bool began = false;
  bool dragging = false;
  bool scrolled = false;
  bool suppressPress = false;
  bool fling = false;
  ScrollEndDragEvent endMetrics;
  {
    std::lock_guard lock(surface->mutex);
    if (phase == TouchPhase::Start) {
      surface->animatedScrollTag = 0;
      surface->active = {};
      auto root = surface->nodes.find(host);
      if (root == surface->nodes.end())
        return TouchResult::Ignored;
      // Restrict hits to the host that received the window-local touch.
      for (auto it = root->second.children.rbegin();
           it != root->second.children.rend();
           ++it) {
        auto hit = hitTest(*surface, *it, SkMatrix::I(), page);
        if (hit.emitter || hit.embedded) {
          surface->active = std::move(hit);
          break;
        }
      }
      surface->suppressPress = surface->momentum.tag != 0 &&
          surface->active.scrollTag == surface->momentum.tag;
      if (surface->momentum.tag)
        stopMomentum(*surface);
      surface->lastMoveTime = milliseconds;
      surface->lastMove = page;
      surface->dragVelocity = 0;
      surface->start = page;
      surface->dragging = false;
      if (surface->active.scrollTag)
        surface->startOffset =
            surface->nodes.at(surface->active.scrollTag).offset;
    }
    suppressPress = surface->suppressPress;
    hit = surface->active;
    if (hit.scrollTag) {
      auto& node = surface->nodes.at(hit.scrollTag);
      const bool horizontal = isHorizontal(node);
      auto displacement = surface->start - page;
      auto distance = horizontal ? displacement.x : displacement.y;
      auto crossDistance = horizontal ? displacement.y : displacement.x;
      auto elapsed = milliseconds - surface->lastMoveTime;
      if (phase == TouchPhase::Move && elapsed > 0) {
        auto delta = surface->lastMove - page;
        Float speed = (horizontal ? delta.x : delta.y) / elapsed;
        Float weight =
            surface->dragVelocity == 0 ? 1 : -std::expm1(-elapsed / 32);
        surface->dragVelocity += weight *
            (std::clamp(speed, Float{-8}, Float{8}) - surface->dragVelocity);
        surface->lastMoveTime = milliseconds;
        surface->lastMove = page;
      }
      began = !surface->dragging && phase == TouchPhase::Move &&
          maxOffset(node) > 0 && std::abs(distance) > 6 &&
          std::abs(distance) > std::abs(crossDistance);
      surface->dragging |= began;
      dragging = surface->dragging;
      if (dragging) {
        if (phase == TouchPhase::Move) {
          auto previous = node.offset;
          setScrollOffset(
              node,
              std::clamp(
                  surface->startOffset + distance, Float{0}, maxOffset(node)));
          scrolled = node.offset != previous;
        }
        scrollEmitter = node.view.eventEmitter;
        metrics = scrollMetrics(node, milliseconds);
        endMetrics = ScrollEndDragEvent(metrics);
        if (phase == TouchPhase::End && elapsed >= 0 && elapsed < 100) {
          auto speed = surface->dragVelocity *
              static_cast<Float>(std::exp(-elapsed / 50));
          auto rate = static_cast<const ScrollViewProps&>(*node.view.props)
                          .decelerationRate;
          if (rate > 0 && std::abs(speed) > stopSpeed &&
              ((speed < 0 && node.offset > 0) ||
               (speed > 0 && node.offset < maxOffset(node)))) {
            auto decay = -std::log(std::min<Float>(rate, 0.9995));
            surface->momentum = {
                hit.scrollTag, speed, decay, FrameClock::now(), milliseconds};
            fling = true;
          }
        }
      }
    }
    if (phase == TouchPhase::End || phase == TouchPhase::Cancel) {
      surface->active = {};
      surface->dragging = false;
    }
  }
  if (dragging) {
    if (auto emitter = std::dynamic_pointer_cast<const ScrollViewEventEmitter>(
            scrollEmitter)) {
      if (began)
        emitter->onScrollBeginDrag(metrics);
      if (phase == TouchPhase::Move)
        emitter->onScroll(metrics);
      else {
        emitter->onScrollEndDrag(endMetrics);
        if (fling)
          emitter->onMomentumScrollBegin(metrics);
      }
    }
    scrolled |= fling;
    if (scrolled)
      surface->invalidate();
    if (!began)
      return scrolled ? TouchResult::Scrolled : TouchResult::Handled;
    phase = TouchPhase::Cancel;
  }
  if (suppressPress)
    return scrolled ? TouchResult::Scrolled : TouchResult::Handled;
  if (!hit.emitter)
    return TouchResult::Ignored;
  Touch point{};
  point.pagePoint = page;
  point.screenPoint = screen;
  const auto local = hit.pageToLocal.mapPoint(SkPoint::Make(page.x, page.y));
  point.offsetPoint = {local.x(), local.y()};
  point.target = hit.tag;
  point.timestamp = milliseconds / 1000;
  TouchEvent event{};
  event.changedTouches.insert(point);
  if (phase == TouchPhase::Start || phase == TouchPhase::Move) {
    event.touches.insert(point);
    event.targetTouches.insert(point);
  }
  switch (phase) {
    case TouchPhase::Start:
      hit.emitter->onTouchStart(event);
      break;
    case TouchPhase::Move:
      hit.emitter->onTouchMove(event);
      break;
    case TouchPhase::End:
      hit.emitter->onTouchEnd(event);
      break;
    case TouchPhase::Cancel:
      hit.emitter->onTouchCancel(event);
      break;
  }
  return scrolled ? TouchResult::Scrolled : TouchResult::Handled;
}
} // namespace facebook::react::skia
#endif
