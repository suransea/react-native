/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTSkiaMetalRenderer.h"

#ifdef RCT_SKIA_METAL
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <react/renderer/components/text/SkiaSurface.h>

#include <vector>
// The prebuilt Skia library uses its release ABI in every app configuration.
#define SK_RELEASE 1
#include "include/core/SkCanvas.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/mtl/GrMtlBackendContext.h"
#include "include/gpu/ganesh/mtl/GrMtlBackendSurface.h"
#include "include/gpu/ganesh/mtl/GrMtlDirectContext.h"

namespace {
struct Draw {
  int tag;
  int revision;
  CGAffineTransform transform;
  CGRect clip;
  NSArray<UIBezierPath *> *paths;
  CGFloat opacity;
};
struct Batch {
  UIView *owner;
  NSInteger z;
  std::vector<Draw> draws;
};

SkPath skPath(CGPathRef path)
{
  SkPathBuilder builder;
  CGPathApply(path, &builder, [](void *context, const CGPathElement *element) {
    auto &p = *static_cast<SkPathBuilder *>(context);
    auto *pts = element->points;
    switch (element->type) {
      case kCGPathElementMoveToPoint:
        p.moveTo(pts[0].x, pts[0].y);
        break;
      case kCGPathElementAddLineToPoint:
        p.lineTo(pts[0].x, pts[0].y);
        break;
      case kCGPathElementAddQuadCurveToPoint:
        p.quadTo(pts[0].x, pts[0].y, pts[1].x, pts[1].y);
        break;
      case kCGPathElementAddCurveToPoint:
        p.cubicTo(pts[0].x, pts[0].y, pts[1].x, pts[1].y, pts[2].x, pts[2].y);
        break;
      case kCGPathElementCloseSubpath:
        p.close();
        break;
    }
  });
  return builder.detach();
}

bool drawBatch(int surface, const Batch &batch, SkCanvas &canvas)
{
  for (const auto &draw : batch.draws) {
    SkAutoCanvasRestore restore(&canvas, true);
    auto clip = draw.clip;
    canvas.clipRect(SkRect::MakeXYWH(clip.origin.x, clip.origin.y, clip.size.width, clip.size.height));
    for (UIBezierPath *path in draw.paths)
      canvas.clipPath(skPath(path.CGPath), true);
    auto t = draw.transform;
    canvas.concat(SkMatrix::MakeAll(t.a, t.c, t.tx, t.b, t.d, t.ty, 0, 0, 1));
    if (draw.opacity < 1)
      canvas.saveLayerAlphaf(nullptr, draw.opacity);
    if (!facebook::react::skia::drawNode(surface, draw.tag, draw.revision, canvas))
      return false;
  }
  return true;
}
} // namespace

// Scene mounting and drawing run on the main queue. Each scene owns its
// composition layers; their GPU resources can share the same command queue.
@interface RCTSkiaMetalContext : NSObject {
 @public
  id<MTLCommandQueue> queue;
  sk_sp<GrDirectContext> ganesh;
}
+ (instancetype)sharedContext;
@end

@implementation RCTSkiaMetalContext
+ (instancetype)sharedContext
{
  static __weak RCTSkiaMetalContext *shared;
  RCTSkiaMetalContext *result = shared;
  if (result)
    return result;
  id<MTLDevice> device = MTLCreateSystemDefaultDevice();
  id<MTLCommandQueue> commandQueue = [device newCommandQueue];
  if (!commandQueue)
    return nil;
  GrMtlBackendContext backend;
  backend.fDevice.retain((__bridge GrMTLHandle)device);
  backend.fQueue.retain((__bridge GrMTLHandle)commandQueue);
  auto context = GrDirectContexts::MakeMetal(backend);
  if (!context)
    return nil;
  result = [self new];
  result->queue = commandQueue;
  result->ganesh = std::move(context);
  shared = result;
  return result;
}
@end

#endif

@implementation RCTSkiaMetalRenderer {
#ifdef RCT_SKIA_METAL
  RCTSkiaMetalContext *_backend;
  NSMutableArray<CAMetalLayer *> *_layers;
  std::vector<Batch> _batches;
  BOOL _newBatch;
  BOOL _includesNative;
#endif
}

+ (instancetype)renderer
{
#ifdef RCT_SKIA_METAL
  RCTSkiaMetalContext *backend = [RCTSkiaMetalContext sharedContext];
  if (!backend)
    return nil;
  RCTSkiaMetalRenderer *renderer = [self new];
  renderer->_backend = backend;
  renderer->_layers = [NSMutableArray new];
  return renderer;
#else
  return nil;
#endif
}

- (void)beginFrame
{
#ifdef RCT_SKIA_METAL
  _batches.clear();
  _newBatch = YES;
  _includesNative = NO;
#endif
}

- (void)endBatch
{
#ifdef RCT_SKIA_METAL
  _newBatch = YES;
  _includesNative = YES;
#endif
}

- (void)addTag:(int)tag
      revision:(int)revision
         owner:(UIView *)owner
             z:(NSInteger)z
     transform:(CGAffineTransform)transform
          clip:(CGRect)clip
         paths:(NSArray<UIBezierPath *> *)paths
       opacity:(CGFloat)opacity
{
#ifdef RCT_SKIA_METAL
  if (_newBatch || _batches.back().owner != owner) {
    _batches.push_back({owner, z, {}});
    _newBatch = NO;
  }
  _batches.back().draws.push_back({tag, revision, transform, clip, paths, opacity});
#endif
}

- (BOOL)presentSurface:(int)surface
                  root:(UIView *)root
                 scale:(CGFloat)scale
             presented:(void (^_Nullable)(CFTimeInterval time))presented
{
#ifdef RCT_SKIA_METAL
  NSMutableArray<id<CAMetalDrawable>> *drawables = [NSMutableArray new];
  BOOL independent = !_includesNative && _batches.size() == 1 && _batches.front().owner == root && _layers.count == 1;
  NSUInteger used = 0;
  for (const auto &batch : _batches) {
    CGRect frame = CGRectIntersection(batch.owner.bounds, [batch.owner convertRect:root.bounds fromView:root]);
    CGRect painted = CGRectNull;
    for (const auto &draw : batch.draws)
      painted = CGRectUnion(painted, draw.clip);
    frame = CGRectIntersection(frame, painted);
    if (CGRectIsEmpty(frame))
      continue;
    auto toPixels = CGAffineTransformMakeScale(scale, scale);
    CGRect pixels = CGRectIntegral(CGRectApplyAffineTransform(frame, toPixels));
    frame = CGRectApplyAffineTransform(pixels, CGAffineTransformInvert(toPixels));
    if (used == _layers.count) {
      CAMetalLayer *layer = [CAMetalLayer layer];
      layer.device = _backend->queue.device;
      layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
      layer.opaque = NO;
      layer.framebufferOnly = NO;
      [_layers addObject:layer];
    }
    CAMetalLayer *layer = _layers[used++];
    independent = independent && layer.superlayer == batch.owner.layer && CGRectEqualToRect(layer.frame, frame) &&
        CGSizeEqualToSize(layer.drawableSize, pixels.size);
    layer.presentsWithTransaction = !independent;
    if (layer.superlayer != batch.owner.layer)
      [batch.owner.layer addSublayer:layer];
    layer.frame = frame;
    layer.zPosition = batch.z;
    CGSize size = pixels.size;
    if (!CGSizeEqualToSize(size, layer.drawableSize))
      layer.drawableSize = size;
    id<CAMetalDrawable> drawable = [layer nextDrawable];
    if (!drawable)
      return NO;
    GrMtlTextureInfo info;
    info.fTexture.retain((__bridge GrMTLHandle)drawable.texture);
    auto target = GrBackendRenderTargets::MakeMtl(
        static_cast<int>(drawable.texture.width), static_cast<int>(drawable.texture.height), info);
    auto gpu = SkSurfaces::WrapBackendRenderTarget(
        _backend->ganesh.get(),
        target,
        kTopLeft_GrSurfaceOrigin,
        kBGRA_8888_SkColorType,
        SkColorSpace::MakeSRGB(),
        nullptr);
    if (!gpu)
      return NO;
    auto &canvas = *gpu->getCanvas();
    canvas.clear(SK_ColorTRANSPARENT);
    canvas.scale(scale, scale);
    canvas.translate(-frame.origin.x, -frame.origin.y);
    // Submit recorded work before releasing the drawable, including when a
    // concurrent mount invalidates a node partway through this batch.
    const bool batchComplete = drawBatch(surface, batch, canvas);
    if (!_backend->ganesh->flushAndSubmit(gpu.get()).fSuccess || !batchComplete)
      return NO;
    [drawables addObject:drawable];
  }
  while (_layers.count > used) {
    [_layers.lastObject removeFromSuperlayer];
    [_layers removeLastObject];
  }
  if (drawables.count) {
    id<MTLCommandBuffer> presentation = [_backend->queue commandBuffer];
    if (!presentation)
      return NO;
    if (presented) {
      __block NSUInteger remaining = drawables.count;
      __block CFTimeInterval earliest = DBL_MAX;
      __block CFTimeInterval latest = 0;
      for (id<CAMetalDrawable> drawable in drawables) {
        [drawable addPresentedHandler:^(id<MTLDrawable> completed) {
          CFTimeInterval time = completed.presentedTime;
          dispatch_async(dispatch_get_main_queue(), ^{
            earliest = MIN(earliest, time);
            latest = MAX(latest, time);
            if (--remaining == 0)
              presented(earliest > 0 && latest == earliest ? latest : 0);
          });
        }];
      }
    }
    if (independent) {
      for (id<CAMetalDrawable> drawable in drawables)
        [presentation presentDrawable:drawable];
      [presentation commit];
    } else {
      // Commit geometry changes and native siblings together with their Metal images.
      [presentation commit];
      [presentation waitUntilScheduled];
      if (presentation.status == MTLCommandBufferStatusError)
        return NO;
      for (id<CAMetalDrawable> drawable in drawables)
        [drawable present];
    }
  } else if (presented) {
    presented(0);
  }
  _batches.clear();
  return YES;
#else
  return NO;
#endif
}

- (void)removeLayers
{
#ifdef RCT_SKIA_METAL
  for (CAMetalLayer *layer in _layers)
    [layer removeFromSuperlayer];
  [_layers removeAllObjects];
  _batches.clear();
#endif
}

@end
