/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include <react/renderer/components/text/SkiaSurface.h>

namespace facebook::react::skia {

// Fabric also queries the scene while mounting ordinary native surfaces. When
// the backend is omitted these queries delegate all work to the platform.
bool available() {
  return false;
}

bool contains(SurfaceId) {
  return false;
}

void attach(SurfaceId, std::function<void()>, LoadImage) {}

void detach(SurfaceId) {}

void completeImage(SurfaceId, Tag, uint64_t, const void*, int, int, size_t) {}

std::vector<Tag> nativeContentHosts(SurfaceId) {
  return {};
}
bool mount(const MountingTransaction&, ShadowViewMutationList&) {
  return false;
}

bool isSceneNode(const ShadowView&) {
  return false;
}

std::optional<TextMeasurement> measure(
    SurfaceId,
    const AttributedString&,
    const ParagraphAttributes&,
    const LayoutConstraints&,
    LinesMeasurements*) {
  return std::nullopt;
}

Float baseline(const AttributedString&, const ParagraphAttributes&, Float) {
  return 0;
}

Tag nativeResponderHost(SurfaceId, Tag tag) {
  return tag;
}

ComponentHandle virtualComponentHandle(SurfaceId, Tag) {
  return {};
}
Props::Shared virtualProps(SurfaceId, Tag) {
  return nullptr;
}

bool setVirtualProps(SurfaceId, Tag, Props::Shared) {
  return false;
}

bool setPortal(SurfaceId, Tag, bool) {
  return false;
}

bool scrollTo(SurfaceId, Tag, Point, bool, bool) {
  return false;
}

bool updateAnimated(SurfaceId, Tag, float, const float*) {
  return false;
}

TouchTarget resolveTouchTarget(SurfaceId, Tag, Point, const HitFrameHandle&) {
  return {};
}

bool canPanFromEmbeddedView(
    SurfaceId,
    Tag,
    Point,
    Point,
    const HitFrameHandle&) {
  return false;
}

bool hasVirtualTouchTarget(SurfaceId, Tag, Point) {
  return false;
}

bool hasVirtualTouchTarget(SurfaceId, Tag, Point, const HitFrameHandle&) {
  return false;
}

std::vector<int32_t>
embeddedTouchTarget(SurfaceId, Tag, Point, float, const HitFrameHandle&) {
  return {};
}

bool sameTouchTarget(
    SurfaceId,
    Tag,
    Point,
    float,
    const HitFrameHandle&,
    const HitFrameHandle&) {
  return false;
}

std::vector<int32_t>
gesturePath(SurfaceId, Tag, Point, float, const HitFrameHandle&) {
  return {};
}

TouchResult touch(
    SurfaceId,
    Tag,
    TouchPhase,
    Point,
    Point,
    double,
    bool,
    const HitFrameHandle&) {
  return TouchResult::Ignored;
}

TouchResult touch(
    SurfaceId,
    Tag,
    TouchPhase,
    Point,
    Point,
    double,
    bool,
    const HitFrameHandle&,
    Point) {
  return TouchResult::Ignored;
}

std::vector<int32_t> frame(
    SurfaceId,
    Tag,
    float,
    std::vector<int32_t>& geometry,
    HitFrameHandle& hitFrame) {
  geometry.clear();
  hitFrame.reset();
  return {};
}

std::vector<int32_t> gesturePath(SurfaceId, Tag, Point, float) {
  return {};
}

TouchResult touch(SurfaceId, Tag, TouchPhase, Point, Point, double, bool) {
  return TouchResult::Ignored;
}

std::vector<int32_t> accessibilityFrame(SurfaceId, Tag) {
  return {};
}

std::vector<int32_t> frame(SurfaceId, Tag, HitFrameHandle& hitFrame) {
  hitFrame.reset();
  return {};
}

std::vector<int32_t> frame(SurfaceId, Tag) {
  return {};
}

std::vector<int32_t>
frame(SurfaceId, Tag, float, std::vector<int32_t>& geometry) {
  geometry.clear();
  return {};
}

std::vector<int32_t> platformGeometry(SurfaceId, float) {
  return {};
}

bool drawNode(SurfaceId, Tag, int, SkCanvas&) {
  return false;
}
bool rasterNode(SurfaceId, Tag, int, void*, int, int, size_t, float, int, int) {
  return false;
}

std::vector<SemanticsNode> semantics(SurfaceId, Tag) {
  return {};
}

bool performSemanticAction(SurfaceId, Tag, int) {
  return false;
}

#ifdef ANDROID
void registerFonts() {}
#endif

} // namespace facebook::react::skia
