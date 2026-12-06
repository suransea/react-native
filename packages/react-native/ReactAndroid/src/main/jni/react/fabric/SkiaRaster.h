/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <react/cxxstableapi/PrivateGuard.h>

#include <android/bitmap.h>
#include <fbjni/fbjni.h>
#include <react/renderer/components/image/ImageShadowNode.h>
#include <react/renderer/components/text/SkiaSurface.h>
#include "SkiaGpuRaster.h"

namespace facebook::react {
class RasterCancellation : public jni::JavaClass<RasterCancellation> {
 public:
  static constexpr auto kJavaDescriptor = "Ljava/lang/Runnable;";
};
class SemanticsCollector : public jni::JavaClass<SemanticsCollector> {
 public:
  static constexpr auto kJavaDescriptor = "Lcom/facebook/react/fabric/SkiaAccessibility;";
};
class SkiaHitFrame : public jni::HybridClass<SkiaHitFrame> {
 public:
  static constexpr auto kJavaDescriptor = "Lcom/facebook/react/fabric/SkiaRaster$HitFrame;";
  explicit SkiaHitFrame(skia::HitFrameHandle value) : handle(std::move(value)) {}
  const skia::HitFrameHandle handle;
};
class SkiaRaster : public jni::JavaClass<SkiaRaster> {
 public:
  static constexpr auto kJavaDescriptor = "Lcom/facebook/react/fabric/SkiaRaster;";
  static void attach(jni::alias_ref<SkiaRaster> self, jint id)
  {
    auto host = std::make_shared<jni::global_ref<SkiaRaster>>(jni::make_global(self));
    skia::attach(
        id,
        [host, id] {
          static auto invalidate = javaClassStatic()->getMethod<void(jint)>("invalidate");
          invalidate(*host, id);
        },
        [host, id](const ShadowView &view, uint64_t request) -> skia::CancelImage {
          const auto &state = static_cast<const ImageShadowNode::ConcreteState &>(*view.state);
          const auto source = state.getData().getImageSource();
          if (!source.headers.empty() || !source.body.empty() || (!source.method.empty() && source.method != "GET")) {
            skia::completeImage(id, view.tag, request, nullptr, 0, 0, 0);
            return {};
          }
          static auto load =
              javaClassStatic()->getMethod<RasterCancellation(jint, jint, jlong, jni::alias_ref<jni::JString>)>("load");
          auto local = load(*host, id, view.tag, static_cast<jlong>(request), jni::make_jstring(source.uri));
          auto cancel = std::make_shared<jni::global_ref<RasterCancellation>>(jni::make_global(local));
          return [cancel] {
            static auto run = RasterCancellation::javaClassStatic()->getMethod<void()>("run");
            run(*cancel);
          };
        });
  }
  static void complete(jni::alias_ref<jclass>, jint id, jint tag, jlong request, jni::alias_ref<jobject> bitmap)
  {
    auto env = jni::Environment::current();
    AndroidBitmapInfo info{};
    void *pixels = nullptr;
    if (bitmap && AndroidBitmap_getInfo(env, bitmap.get(), &info) == ANDROID_BITMAP_RESULT_SUCCESS &&
        info.format == ANDROID_BITMAP_FORMAT_RGBA_8888 &&
        AndroidBitmap_lockPixels(env, bitmap.get(), &pixels) == ANDROID_BITMAP_RESULT_SUCCESS) {
      skia::completeImage(id, tag, request, pixels, info.width, info.height, info.stride);
      AndroidBitmap_unlockPixels(env, bitmap.get());
    } else {
      skia::completeImage(id, tag, request, nullptr, 0, 0, 0);
    }
  }
  static jlong createGpu(jni::alias_ref<jclass>)
  {
    return reinterpret_cast<jlong>(skia::createGpuRaster());
  }
  static void releaseGpu(jni::alias_ref<jclass>, jlong raster)
  {
    skia::releaseGpuRaster(reinterpret_cast<skia::GpuRaster *>(raster));
  }
  static jboolean gpuNode(
      jni::alias_ref<jclass>,
      jlong raster,
      jni::alias_ref<jobject> buffer,
      jint surface,
      jint tag,
      jint revision,
      jint w,
      jint h,
      jfloat scale,
      jint left,
      jint top)
  {
    return skia::drawHardwareBuffer(
        reinterpret_cast<skia::GpuRaster *>(raster),
        jni::Environment::current(),
        buffer.get(),
        surface,
        tag,
        revision,
        w,
        h,
        scale,
        left,
        top);
  }
  static jboolean rasterNode(
      jni::alias_ref<jclass>,
      jint id,
      jint tag,
      jint revision,
      jni::alias_ref<jobject> bitmap,
      jfloat scale,
      jint left,
      jint top)
  {
    auto env = jni::Environment::current();
    AndroidBitmapInfo info{};
    void *pixels = nullptr;
    if (AndroidBitmap_getInfo(env, bitmap.get(), &info) != ANDROID_BITMAP_RESULT_SUCCESS ||
        info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 ||
        AndroidBitmap_lockPixels(env, bitmap.get(), &pixels) != ANDROID_BITMAP_RESULT_SUCCESS)
      return false;
    bool moving = skia::rasterNode(id, tag, revision, pixels, info.width, info.height, info.stride, scale, left, top);
    AndroidBitmap_unlockPixels(env, bitmap.get());
    return moving;
  }
  static jni::local_ref<jni::JArrayInt> gesturePath(
      jni::alias_ref<jclass>,
      jint id,
      jint host,
      jfloat x,
      jfloat y,
      jfloat density,
      jni::alias_ref<SkiaHitFrame::jhybridobject> selected)
  {
    auto path = skia::gesturePath(id, host, {x, y}, density, selected ? selected->cthis()->handle : nullptr);
    auto array = jni::JArrayInt::newArray(path.size());
    if (!path.empty())
      array->setRegion(0, path.size(), path.data());
    return array;
  }

  static jni::local_ref<jni::JArrayInt> embeddedTouchTarget(
      jni::alias_ref<jclass>,
      jint id,
      jint host,
      jfloat x,
      jfloat y,
      jfloat density,
      jni::alias_ref<SkiaHitFrame::jhybridobject> selected)
  {
    auto path = skia::embeddedTouchTarget(id, host, {x, y}, density, selected ? selected->cthis()->handle : nullptr);
    auto array = jni::JArrayInt::newArray(path.size());
    if (!path.empty())
      array->setRegion(0, path.size(), path.data());
    return array;
  }

  static jboolean sameTouchTarget(
      jni::alias_ref<jclass>,
      jint id,
      jint host,
      jfloat x,
      jfloat y,
      jfloat density,
      jni::alias_ref<SkiaHitFrame::jhybridobject> first,
      jni::alias_ref<SkiaHitFrame::jhybridobject> second)
  {
    return skia::sameTouchTarget(id, host, {x, y}, density, first->cthis()->handle, second->cthis()->handle);
  }

  static jint touch(
      jni::alias_ref<jclass>,
      jint id,
      jint host,
      jint phase,
      jfloat x,
      jfloat y,
      jfloat screenX,
      jfloat screenY,
      jdouble time,
      jni::alias_ref<SkiaHitFrame::jhybridobject> selected)
  {
    return static_cast<jint>(skia::touch(
        id,
        host,
        static_cast<skia::TouchPhase>(phase),
        {x, y},
        {screenX, screenY},
        time,
        true,
        selected ? selected->cthis()->handle : nullptr));
  }
  static jni::local_ref<jni::JArrayInt> geometry(jni::alias_ref<jclass>, jint id, jfloat density)
  {
    auto geometry = skia::platformGeometry(id, density);
    auto result = jni::JArrayInt::newArray(geometry.size());
    if (!geometry.empty())
      result->setRegion(0, geometry.size(), geometry.data());
    return result;
  }

  static jni::local_ref<jni::JArrayInt> frame(
      jni::alias_ref<jclass>,
      jint id,
      jint host,
      jfloat density,
      jni::alias_ref<jni::JArrayClass<SkiaHitFrame::jhybridobject>> recorded)
  {
    skia::HitFrameHandle hitFrame;
    std::vector<int32_t> geometry;
    auto entries = skia::frame(id, host, density, geometry, hitFrame);
    auto previous = recorded->getElement(0);
    if (!hitFrame) {
      recorded->setElement(0, nullptr);
    } else if (!previous || previous->cthis()->handle != hitFrame) {
      recorded->setElement(0, SkiaHitFrame::newObjectCxxArgs(std::move(hitFrame)).get());
    }
    if (entries.empty())
      return jni::JArrayInt::newArray(0);
    // Keep the draw indices relative to index zero. The last word marks the
    // boundary between draw commands and embedded-view geometry.
    const jint drawEnd = static_cast<jint>(entries.size());
    const jint end = drawEnd + static_cast<jint>(geometry.size());
    auto array = jni::JArrayInt::newArray(end + 1);
    array->setRegion(0, drawEnd, entries.data());
    if (!geometry.empty())
      array->setRegion(drawEnd, geometry.size(), geometry.data());
    array->setRegion(end, 1, &drawEnd);
    return array;
  }

  static jboolean hasVirtualNode(jni::alias_ref<jclass>, jint surface, jint tag)
  {
    return skia::virtualProps(surface, tag) != nullptr;
  }

  static jboolean
  animated(jni::alias_ref<jclass>, jint surface, jint tag, jfloat alpha, jni::alias_ref<jni::JArrayFloat> transform)
  {
    float matrix[16];
    if (transform)
      transform->getRegion(0, 16, matrix);
    return skia::updateAnimated(surface, tag, alpha, transform ? matrix : nullptr);
  }

  static jboolean portal(jni::alias_ref<jclass>, jint id, jint tag, jboolean redirected)
  {
    return skia::setPortal(id, tag, redirected);
  }

  static void semantics(jni::alias_ref<jclass>, jint surface, jint host, jni::alias_ref<SemanticsCollector> collector)
  {
    static auto add = SemanticsCollector::javaClassStatic()
                          ->getMethod<void(
                              jint,
                              jfloat,
                              jfloat,
                              jfloat,
                              jfloat,
                              jni::alias_ref<jni::JString>,
                              jni::alias_ref<jni::JString>,
                              jint)>("add");
    for (const auto &n : skia::semantics(surface, host)) {
      auto origin = n.bounds.origin;
      add(collector,
          n.tag,
          origin.x,
          origin.y,
          origin.x + n.bounds.size.width,
          origin.y + n.bounds.size.height,
          jni::make_jstring(n.label),
          jni::make_jstring(n.role),
          n.flags);
    }
  }
  static jboolean semanticAction(jni::alias_ref<jclass>, jint surface, jint tag, jint action)
  {
    return skia::performSemanticAction(surface, tag, action);
  }

  static jboolean isAvailable(jni::alias_ref<jclass>)
  {
    return skia::available();
  }

  static void registerNatives()
  {
    javaClassStatic()->registerNatives({
        makeNativeMethod("createGpu", SkiaRaster::createGpu),
        makeNativeMethod("releaseGpu", SkiaRaster::releaseGpu),
        makeNativeMethod("gpuNode", SkiaRaster::gpuNode),
        makeNativeMethod("isAvailable", SkiaRaster::isAvailable),
        makeNativeMethod("semantics", SkiaRaster::semantics),
        makeNativeMethod("semanticAction", SkiaRaster::semanticAction),
        makeNativeMethod("attach", SkiaRaster::attach),
        makeNativeMethod("complete", "(IIJLandroid/graphics/Bitmap;)V", SkiaRaster::complete),
        makeNativeMethod("rasterNode", "(IIILandroid/graphics/Bitmap;FII)Z", SkiaRaster::rasterNode),
        makeNativeMethod("portal", SkiaRaster::portal),
        makeNativeMethod("frame", SkiaRaster::frame),
        makeNativeMethod("hasVirtualNode", SkiaRaster::hasVirtualNode),
        makeNativeMethod("animated", SkiaRaster::animated),
        makeNativeMethod("geometry", SkiaRaster::geometry),
        makeNativeMethod("embeddedTouchTarget", SkiaRaster::embeddedTouchTarget),
        makeNativeMethod("gesturePath", SkiaRaster::gesturePath),
        makeNativeMethod("sameTouchTarget", SkiaRaster::sameTouchTarget),
        makeNativeMethod("touchInFrame", SkiaRaster::touch),
    });
  }
};
} // namespace facebook::react
