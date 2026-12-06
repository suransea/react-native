/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "SkiaGpuRaster.h"

#ifdef REACT_NATIVE_SKIA_GPU
#include <EGL/egl.h>
#include <GLES3/gl3.h>

// Extension declarations depend on the core GL types.
#include <EGL/eglext.h>
#include <GLES2/gl2ext.h>
#include <android/hardware_buffer_jni.h>
#include <dlfcn.h>
#include <memory>

#include <react/renderer/components/text/SkiaSurface.h>
// The prebuilt Skia library uses its release ABI in every app configuration.
#define SK_RELEASE 1
#include "include/core/SkCanvas.h"
#include "include/core/SkColorSpace.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/gl/GrGLBackendSurface.h"
#include "include/gpu/ganesh/gl/GrGLDirectContext.h"
#include "include/gpu/ganesh/gl/GrGLTypes.h"
#endif

namespace facebook::react::skia {
#ifdef REACT_NATIVE_SKIA_GPU
namespace {
// A custom native component may have its own EGL context on the UI thread.
struct RestoreCurrent {
  EGLDisplay working;
  EGLDisplay previous = eglGetCurrentDisplay();
  EGLContext context = eglGetCurrentContext();
  EGLSurface read = eglGetCurrentSurface(EGL_READ);
  EGLSurface draw = eglGetCurrentSurface(EGL_DRAW);
  EGLenum api = eglQueryAPI();

  ~RestoreCurrent() {
    eglBindAPI(api);
    eglMakeCurrent(
        previous == EGL_NO_DISPLAY ? working : previous, draw, read, context);
  }
};
} // namespace

struct GpuContext {
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLContext context = EGL_NO_CONTEXT;
  EGLSurface pbuffer = EGL_NO_SURFACE;
  sk_sp<GrDirectContext> skia;
  using FromJava = AHardwareBuffer* (*)(JNIEnv*, jobject);
  FromJava fromJava = reinterpret_cast<FromJava>(
      dlsym(RTLD_DEFAULT, "AHardwareBuffer_fromHardwareBuffer"));
  PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC clientBuffer =
      reinterpret_cast<PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC>(
          eglGetProcAddress("eglGetNativeClientBufferANDROID"));
  PFNEGLCREATEIMAGEKHRPROC createImage =
      reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(
          eglGetProcAddress("eglCreateImageKHR"));
  PFNEGLDESTROYIMAGEKHRPROC destroyImage =
      reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
          eglGetProcAddress("eglDestroyImageKHR"));
  PFNGLEGLIMAGETARGETTEXTURE2DOESPROC bindImage =
      reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
          eglGetProcAddress("glEGLImageTargetTexture2DOES"));

  bool makeCurrent() const {
    return eglBindAPI(EGL_OPENGL_ES_API) &&
        eglMakeCurrent(display, pbuffer, pbuffer, context);
  }

  ~GpuContext() {
    if (display == EGL_NO_DISPLAY)
      return;
    {
      RestoreCurrent restore{display};
      if (skia && !makeCurrent())
        skia->abandonContext();
      skia.reset();
    }
    if (pbuffer != EGL_NO_SURFACE)
      eglDestroySurface(display, pbuffer);
    if (context != EGL_NO_CONTEXT)
      eglDestroyContext(display, context);
    eglTerminate(display);
  }
};

struct GpuRaster {
  std::shared_ptr<GpuContext> context;
};

static std::shared_ptr<GpuContext> createContext() {
  auto r = std::make_shared<GpuContext>();
  if (!r->fromJava || !r->clientBuffer || !r->createImage || !r->destroyImage ||
      !r->bindImage)
    return nullptr;
  auto display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr))
    return nullptr;
  r->display = display;
  RestoreCurrent restore{display};
  EGLConfig config;
  EGLint count = 0;
  const EGLint format[] = {
      EGL_SURFACE_TYPE,
      EGL_PBUFFER_BIT,
      EGL_RENDERABLE_TYPE,
      EGL_OPENGL_ES3_BIT_KHR,
      EGL_NONE};
  if (!eglChooseConfig(display, format, &config, 1, &count) || count == 0 ||
      !eglBindAPI(EGL_OPENGL_ES_API))
    return nullptr;
  const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  const EGLint size[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
  r->context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
  r->pbuffer = eglCreatePbufferSurface(display, config, size);
  if (r->context == EGL_NO_CONTEXT || r->pbuffer == EGL_NO_SURFACE ||
      !r->makeCurrent())
    return nullptr;
  r->skia = GrDirectContexts::MakeGL();
  return r->skia ? r : nullptr;
}

GpuRaster* createGpuRaster() {
  // All surfaces painted by the same UI thread can use one Ganesh resource
  // cache. The last surface releases the context, even if the thread lives on.
  static thread_local std::weak_ptr<GpuContext> sharedContext;
  auto context = sharedContext.lock();
  if (!context) {
    context = createContext();
    if (!context)
      return nullptr;
    sharedContext = context;
  }
  return new GpuRaster{std::move(context)};
}

void releaseGpuRaster(GpuRaster* raster) {
  delete raster;
}

bool drawHardwareBuffer(
    GpuRaster* raster,
    JNIEnv* env,
    jobject buffer,
    int surface,
    int tag,
    int revision,
    int width,
    int height,
    float scale,
    int left,
    int top) {
  if (!raster || !buffer || width <= 0 || height <= 0)
    return false;
  auto* r = raster->context.get();
  RestoreCurrent restore{r->display};
  if (!r->makeCurrent())
    return false;
  auto native = r->fromJava(env, buffer);
  if (!native)
    return false;
  auto client = r->clientBuffer(native);
  if (!client)
    return false;
  EGLImageKHR image = r->createImage(
      r->display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, client, nullptr);
  if (image == EGL_NO_IMAGE_KHR)
    return false;
  GLuint texture = 0, framebuffer = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  r->bindImage(GL_TEXTURE_2D, image);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glGenFramebuffers(1, &framebuffer);
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  glFramebufferTexture2D(
      GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
  r->skia->resetContext();
  bool ready = false;
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
    GrGLFramebufferInfo info{framebuffer, GL_RGBA8};
    auto target = GrBackendRenderTargets::MakeGL(width, height, 0, 0, info);
    auto gpu = SkSurfaces::WrapBackendRenderTarget(
        r->skia.get(),
        target,
        kTopLeft_GrSurfaceOrigin,
        kRGBA_8888_SkColorType,
        SkColorSpace::MakeSRGB(),
        nullptr);
    if (gpu) {
      auto& canvas = *gpu->getCanvas();
      canvas.clear(SK_ColorTRANSPARENT);
      canvas.translate(-left, -top);
      canvas.scale(scale, scale);
      // Bitmap.wrapHardwareBuffer has no acquire-fence argument. Finish this
      // one immutable tile before exposing it to Android's RenderThread.
      const bool painted = drawNode(surface, tag, revision, canvas);
      // A stale node still recorded a clear into the borrowed framebuffer.
      const bool submitted =
          r->skia->flushAndSubmit(gpu.get(), GrSyncCpu::kYes).fSuccess;
      ready = painted && submitted;
    }
  }
  glDeleteFramebuffers(1, &framebuffer);
  glDeleteTextures(1, &texture);
  r->destroyImage(r->display, image);
  r->skia->resetContext();
  return ready;
}
#else
GpuRaster* createGpuRaster() {
  return nullptr;
}
void releaseGpuRaster(GpuRaster*) {}
bool drawHardwareBuffer(
    GpuRaster*,
    JNIEnv*,
    jobject,
    int,
    int,
    int,
    int,
    int,
    float,
    int,
    int) {
  return false;
}
#endif
} // namespace facebook::react::skia
