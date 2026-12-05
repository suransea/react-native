/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <react/renderer/textlayoutmanager/TextMeasureCache.h>

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>
#include <react/renderer/components/view/AccessibilityPrimitives.h>
#include <react/renderer/core/LayoutConstraints.h>
#include <react/renderer/mounting/MountingTransaction.h>
#include <functional>

namespace facebook::react::skia {
// Register before starting Fabric so measurement and mounting select the same
// backend.
using CancelImage = std::function<void()>;
using LoadImage = std::function<CancelImage(const ShadowView&, uint64_t)>;
void attach(
    SurfaceId id,
    std::function<void()> invalidate,
    LoadImage loadImage);
// The host owns the premultiplied RGBA buffer for the duration of this call.
void completeImage(
    SurfaceId id,
    Tag tag,
    uint64_t request,
    const void* rgba,
    int width,
    int height,
    size_t stride);
void detach(SurfaceId id);
bool contains(SurfaceId id);
std::vector<int32_t> platformGeometry(SurfaceId id, float density);
bool scrollTo(SurfaceId id, Tag tag, Point position, bool end, bool animated);
Props::Shared virtualProps(SurfaceId id, Tag tag);
bool setVirtualProps(SurfaceId id, Tag tag, Props::Shared props);
bool isSceneNode(const ShadowView& view);
bool mount(
    const MountingTransaction& transaction,
    ShadowViewMutationList& platformMutations);
std::optional<TextMeasurement> measure(
    SurfaceId id,
    const AttributedString& text,
    const ParagraphAttributes& attributes,
    const LayoutConstraints& constraints);
Float baseline(const AttributedString& text, Float width);
std::vector<int32_t>
gesturePath(SurfaceId id, Tag host, Point page, float density);
std::vector<int32_t> frame(SurfaceId id, Tag host);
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
bool updateAnimated(Tag tag, float opacity, const float* matrix);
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
    int top);
enum class TouchPhase { Start, Move, End, Cancel };
enum class TouchResult { Ignored, Handled, Scrolled };
TouchResult touch(
    SurfaceId id,
    Tag host,
    TouchPhase phase,
    Point page,
    Point screen,
    double milliseconds);
} // namespace facebook::react::skia
