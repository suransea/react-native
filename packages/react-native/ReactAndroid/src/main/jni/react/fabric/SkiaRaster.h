/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <android/bitmap.h>
#include <fbjni/fbjni.h>
#include <react/renderer/components/image/ImageShadowNode.h>
#include <react/renderer/components/text/SkiaSurface.h>

namespace facebook::react {
class RasterCancellation : public jni::JavaClass<RasterCancellation> {
 public:
  static constexpr auto kJavaDescriptor = "Ljava/lang/Runnable;";
};
class SemanticsCollector : public jni::JavaClass<SemanticsCollector> {
 public:
  static constexpr auto kJavaDescriptor =
      "Lcom/facebook/react/fabric/SkiaAccessibility;";
};
class SkiaRaster : public jni::JavaClass<SkiaRaster> {
 public:
  static constexpr auto kJavaDescriptor =
      "Lcom/facebook/react/fabric/SkiaRaster;";
  static void attach(jni::alias_ref<SkiaRaster> self, jint id) {
    auto host =
        std::make_shared<jni::global_ref<SkiaRaster>>(jni::make_global(self));
    skia::attach(
        id,
        [host, id] {
          static auto invalidate =
              javaClassStatic()->getMethod<void(jint)>("invalidate");
          invalidate(*host, id);
        },
        [host, id](
            const ShadowView& view, uint64_t request) -> skia::CancelImage {
          const auto& state =
              static_cast<const ImageShadowNode::ConcreteState&>(*view.state);
          const auto source = state.getData().getImageSource();
          if (!source.headers.empty() || !source.body.empty() ||
              (!source.method.empty() && source.method != "GET")) {
            skia::completeImage(id, view.tag, request, nullptr, 0, 0, 0);
            return {};
          }
          static auto load =
              javaClassStatic()
                  ->getMethod<RasterCancellation(
                      jint, jint, jlong, jni::alias_ref<jni::JString>)>("load");
          auto local = load(
              *host,
              id,
              view.tag,
              static_cast<jlong>(request),
              jni::make_jstring(source.uri));
          auto cancel = std::make_shared<jni::global_ref<RasterCancellation>>(
              jni::make_global(local));
          return [cancel] {
            static auto run =
                RasterCancellation::javaClassStatic()->getMethod<void()>("run");
            run(*cancel);
          };
        });
  }
  static void complete(
      jni::alias_ref<jclass>,
      jint id,
      jint tag,
      jlong request,
      jni::alias_ref<jobject> bitmap) {
    auto env = jni::Environment::current();
    AndroidBitmapInfo info{};
    void* pixels = nullptr;
    if (bitmap &&
        AndroidBitmap_getInfo(env, bitmap.get(), &info) ==
            ANDROID_BITMAP_RESULT_SUCCESS &&
        info.format == ANDROID_BITMAP_FORMAT_RGBA_8888 &&
        AndroidBitmap_lockPixels(env, bitmap.get(), &pixels) ==
            ANDROID_BITMAP_RESULT_SUCCESS) {
      skia::completeImage(
          id, tag, request, pixels, info.width, info.height, info.stride);
      AndroidBitmap_unlockPixels(env, bitmap.get());
    } else {
      skia::completeImage(id, tag, request, nullptr, 0, 0, 0);
    }
  }
  static jboolean rasterNode(
      jni::alias_ref<jclass>,
      jint id,
      jint tag,
      jint revision,
      jni::alias_ref<jobject> bitmap,
      jfloat scale,
      jint left,
      jint top) {
    auto env = jni::Environment::current();
    AndroidBitmapInfo info{};
    void* pixels = nullptr;
    if (AndroidBitmap_getInfo(env, bitmap.get(), &info) !=
            ANDROID_BITMAP_RESULT_SUCCESS ||
        info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 ||
        AndroidBitmap_lockPixels(env, bitmap.get(), &pixels) !=
            ANDROID_BITMAP_RESULT_SUCCESS)
      return false;
    bool moving = skia::rasterNode(
        id,
        tag,
        revision,
        pixels,
        info.width,
        info.height,
        info.stride,
        scale,
        left,
        top);
    AndroidBitmap_unlockPixels(env, bitmap.get());
    return moving;
  }
  static jni::local_ref<jni::JArrayInt> gesturePath(
      jni::alias_ref<jclass>,
      jint id,
      jint host,
      jfloat x,
      jfloat y,
      jfloat density) {
    auto path = skia::gesturePath(id, host, {x, y}, density);
    auto array = jni::JArrayInt::newArray(path.size());
    if (!path.empty())
      array->setRegion(0, path.size(), path.data());
    return array;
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
      jdouble time) {
    return static_cast<jint>(skia::touch(
        id,
        host,
        static_cast<skia::TouchPhase>(phase),
        {x, y},
        {screenX, screenY},
        time));
  }
  static jni::local_ref<jni::JArrayInt>
  geometry(jni::alias_ref<jclass>, jint id, jfloat density) {
    auto geometry = skia::platformGeometry(id, density);
    auto result = jni::JArrayInt::newArray(geometry.size());
    if (!geometry.empty())
      result->setRegion(0, geometry.size(), geometry.data());
    return result;
  }

  static jni::local_ref<jni::JArrayInt>
  frame(jni::alias_ref<jclass>, jint id, jint host) {
    auto entries = skia::frame(id, host);
    auto array = jni::JArrayInt::newArray(entries.size());
    if (!entries.empty())
      array->setRegion(0, entries.size(), entries.data());
    return array;
  }

  static jboolean animated(
      jni::alias_ref<jclass>,
      jint tag,
      jfloat alpha,
      jni::alias_ref<jni::JArrayFloat> transform) {
    float matrix[16];
    if (transform)
      transform->getRegion(0, 16, matrix);
    return skia::updateAnimated(tag, alpha, transform ? matrix : nullptr);
  }

  static jboolean
  portal(jni::alias_ref<jclass>, jint id, jint tag, jboolean redirected) {
    return skia::setPortal(id, tag, redirected);
  }

  static void semantics(
      jni::alias_ref<jclass>,
      jint surface,
      jint host,
      jni::alias_ref<SemanticsCollector> collector) {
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
    for (const auto& n : skia::semantics(surface, host)) {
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
  static jboolean
  semanticAction(jni::alias_ref<jclass>, jint surface, jint tag, jint action) {
    return skia::performSemanticAction(surface, tag, action);
  }

  static void registerNatives() {
    javaClassStatic()->registerNatives({
        makeNativeMethod("semantics", SkiaRaster::semantics),
        makeNativeMethod("semanticAction", SkiaRaster::semanticAction),
        makeNativeMethod("attach", SkiaRaster::attach),
        makeNativeMethod(
            "complete",
            "(IIJLandroid/graphics/Bitmap;)V",
            SkiaRaster::complete),
        makeNativeMethod(
            "rasterNode",
            "(IIILandroid/graphics/Bitmap;FII)Z",
            SkiaRaster::rasterNode),
        makeNativeMethod("portal", SkiaRaster::portal),
        makeNativeMethod("frame", SkiaRaster::frame),
        makeNativeMethod("animated", SkiaRaster::animated),
        makeNativeMethod("geometry", SkiaRaster::geometry),
        makeNativeMethod("gesturePath", SkiaRaster::gesturePath),
        makeNativeMethod("touch", SkiaRaster::touch),
    });
  }
};
} // namespace facebook::react
