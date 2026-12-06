/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <react/cxxstableapi/PrivateGuard.h>

#include <react/renderer/textlayoutmanager/TextMeasureCache.h>

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>
#include <react/renderer/components/view/AccessibilityPrimitives.h>
#include <react/renderer/core/LayoutConstraints.h>
#include <react/renderer/mounting/MountingTransaction.h>
#include <array>
#include <functional>

class SkCanvas;

namespace facebook::react::skia {
constexpr int RasterWithPaintBounds = 4;
constexpr int ElevatedOutline = 8;
// A frame entry has 23 words followed by optional local paint bounds (x, y, width, height).
constexpr int frameEntryWords(int mode)
{
  if (mode & ElevatedOutline)
    return 25; // Android elevation and shadow color.
  return mode == RasterWithPaintBounds ? 27 : 23;
}
bool available();

// Register before starting Fabric so measurement and mounting select the same
// backend.
using CancelImage = std::function<void()>;
using LoadImage = std::function<CancelImage(const ShadowView &, uint64_t)>;
void attach(SurfaceId id, std::function<void()> invalidate, LoadImage loadImage);
// The host owns the premultiplied RGBA buffer for the duration of this call.
void completeImage(SurfaceId id, Tag tag, uint64_t request, const void *rgba, int width, int height, size_t stride);
void detach(SurfaceId id);
bool contains(SurfaceId id);
std::vector<int32_t> platformGeometry(SurfaceId id, float density);
bool scrollTo(SurfaceId id, Tag tag, Point position, bool end, bool animated);
ComponentHandle virtualComponentHandle(SurfaceId id, Tag tag);
Props::Shared virtualProps(SurfaceId id, Tag tag);
bool setVirtualProps(SurfaceId id, Tag tag, Props::Shared props);
Tag nativeResponderHost(SurfaceId id, Tag tag);
bool isSceneNode(const ShadowView &view);
std::vector<Tag> nativeContentHosts(SurfaceId id);
bool mount(const MountingTransaction &transaction, ShadowViewMutationList &platformMutations);
std::optional<TextMeasurement> measure(
    SurfaceId id,
    const AttributedString &text,
    const ParagraphAttributes &attributes,
    const LayoutConstraints &constraints,
    LinesMeasurements *lines = nullptr);
Float baseline(const AttributedString &text, const ParagraphAttributes &attributes, Float width);
// A handle retains the geometry recorded for one host. The caller drops it
// when input can no longer refer to that frame.
struct RecordedHitFrame;
using HitFrameHandle = std::shared_ptr<const RecordedHitFrame>;
enum class TouchTargetKind { None, Virtual, Embedded, Retired };
struct TouchTarget {
  TouchTargetKind kind{TouchTargetKind::None};
  Tag tag{};
  Point localPoint{};
  Size size{};
  // Row-major homogeneous transform in layout points, before display scaling.
  std::array<float, 9> pageToLocal{};
};
TouchTarget resolveTouchTarget(SurfaceId id, Tag host, Point page, const HitFrameHandle &frame);
bool canPanFromEmbeddedView(SurfaceId id, Tag host, Point start, Point translation, const HitFrameHandle &frame);
bool hasVirtualTouchTarget(SurfaceId id, Tag host, Point page);
bool hasVirtualTouchTarget(SurfaceId id, Tag host, Point page, const HitFrameHandle &frame);
std::vector<int32_t> frame(SurfaceId id, Tag host, HitFrameHandle &hitFrame);
std::vector<int32_t>
embeddedTouchTarget(SurfaceId id, Tag host, Point page, float density, const HitFrameHandle &frame);
bool sameTouchTarget(
    SurfaceId id,
    Tag host,
    Point page,
    float density,
    const HitFrameHandle &first,
    const HitFrameHandle &second);
std::vector<int32_t> gesturePath(SurfaceId id, Tag host, Point page, float density, const HitFrameHandle &hitFrame);
std::vector<int32_t>
frame(SurfaceId id, Tag host, float density, std::vector<int32_t> &embeddedGeometry, HitFrameHandle &hitFrame);
std::vector<int32_t> gesturePath(SurfaceId id, Tag host, Point page, float density);
std::vector<int32_t> accessibilityFrame(SurfaceId id, Tag host);
std::vector<int32_t> frame(SurfaceId id, Tag host);
std::vector<int32_t> frame(SurfaceId id, Tag host, float density, std::vector<int32_t> &embeddedGeometry);
#ifdef ANDROID
void registerFonts();
#endif
struct SemanticsNode {
  Tag tag;
  Rect bounds;
  std::string label, role;
  int flags;
  std::string hint, identifier;
  AccessibilityTraits traits;
};
enum SemanticFlag {
  Text = 1,
  Clickable = 2,
  Disabled = 4,
  Selected = 8,
  Checkable = 16,
  Checked = 32,
  ScrollForward = 64,
  ScrollBackward = 128
};
std::vector<SemanticsNode> semantics(SurfaceId id, Tag host);
bool performSemanticAction(SurfaceId id, Tag tag, int action);
bool setPortal(SurfaceId id, Tag tag, bool redirected);
bool updateAnimated(SurfaceId id, Tag tag, float opacity, const float *matrix);
// Draw local content into a caller-owned canvas, preserving its transform and clip.
bool drawNode(SurfaceId id, Tag tag, int revision, SkCanvas &canvas);
bool rasterNode(
    SurfaceId id,
    Tag tag,
    int revision,
    void *rgba,
    int width,
    int height,
    size_t rowBytes,
    float scale,
    int left,
    int top);
enum class TouchPhase { Start, Move, End, Cancel };
enum class TouchResult { Ignored, Handled, Scrolled, EmbeddedScrollCandidate };
TouchResult touch(
    SurfaceId id,
    Tag host,
    TouchPhase phase,
    Point page,
    Point screen,
    double milliseconds,
    bool observeEmbeddedScroll = false);
TouchResult touch(
    SurfaceId id,
    Tag host,
    TouchPhase phase,
    Point page,
    Point screen,
    double milliseconds,
    bool observeEmbeddedScroll,
    const HitFrameHandle &hitFrame);
// Hit testing uses host coordinates; events report the touch in the React root.
TouchResult touch(
    SurfaceId id,
    Tag host,
    TouchPhase phase,
    Point hostPoint,
    Point screen,
    double milliseconds,
    bool observeEmbeddedScroll,
    const HitFrameHandle &hitFrame,
    Point eventPage);
} // namespace facebook::react::skia
