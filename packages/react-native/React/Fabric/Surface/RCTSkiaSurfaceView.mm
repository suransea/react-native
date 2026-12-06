/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import <React/RCTViewComponentView.h>
#import <os/signpost.h>
#import "../Mounting/RCTComponentViewRegistry.h"
#import "../RCTConversions.h"
#import "RCTSkiaFabricInternals.h"
#import "RCTSkiaMetalRenderer.h"
#import "RCTSkiaNativeTouchGeometry.h"
#import "RCTSkiaScrollViewport.h"

#import <react/renderer/components/image/ImageShadowNode.h>
#import <react/renderer/components/text/SkiaSurface.h>
#import <react/renderer/imagemanager/ImageResponseObserver.h>
#import <react/utils/ManagedObjectWrapper.h>

using namespace facebook::react;

namespace {
class ImageObserver final : public ImageResponseObserver {
 public:
  ImageObserver(SurfaceId surface, Tag tag, uint64_t request) : surface_(surface), tag_(tag), request_(request) {}
  void didReceiveProgress(float, int64_t, int64_t) const override {}
  void didReceiveFailure(const ImageLoadError &) const override
  {
    skia::completeImage(surface_, tag_, request_, nullptr, 0, 0, 0);
  }
  void didReceiveImage(const ImageResponse &response) const override
  {
    UIImage *image = (UIImage *)unwrapManagedObject(response.getImage());
    size_t w = lround(image.size.width * image.scale);
    size_t h = lround(image.size.height * image.scale);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context =
        CGBitmapContextCreate(nullptr, w, h, 8, 0, space, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(space);
    if (!context) {
      skia::completeImage(surface_, tag_, request_, nullptr, 0, 0, 0);
      return;
    }
    CGContextTranslateCTM(context, 0, h);
    CGContextScaleCTM(context, 1, -1);
    UIGraphicsPushContext(context);
    [image drawInRect:CGRectMake(0, 0, w, h)];
    UIGraphicsPopContext();
    skia::completeImage(
        surface_, tag_, request_, CGBitmapContextGetData(context), w, h, CGBitmapContextGetBytesPerRow(context));
    CGContextRelease(context);
  }

 private:
  SurfaceId surface_;
  Tag tag_;
  uint64_t request_;
};
skia::CancelImage loadImage(const ShadowView &view, uint64_t request)
{
  auto state = std::static_pointer_cast<const ImageShadowNode::ConcreteState>(view.state);
  auto observer = std::make_shared<ImageObserver>(view.surfaceId, view.tag, request);
  auto coordinator = state->getData().getImageRequest().getSharedObserverCoordinator();
  coordinator->addObserver(observer);
  return [coordinator, observer] { coordinator->removeObserver(observer); };
}

os_log_t renderLog()
{
  static os_log_t log = os_log_create("org.reactnative.fabric", "Skia");
  return log;
}

float scalar(const std::vector<int32_t> &entries, size_t i)
{
  float value;
  memcpy(&value, &entries[i], sizeof(value));
  return value;
}
} // namespace

@interface RCTSkiaRasterLayer : CALayer
@property (nonatomic, assign) CGRect rasterBounds;
@property (nonatomic, assign) CGFloat rasterScale;
@property (nonatomic, assign) int rasterRevision;
@end

@implementation RCTSkiaRasterLayer
@end

static CGRect retainedRasterBounds(CGRect visible, CGRect bounds)
{
  if (bounds.size.width * bounds.size.height <= 65536 && bounds.size.width <= 2048 && bounds.size.height <= 2048) {
    return bounds;
  }
  const CGFloat step = 128;
  CGFloat x = MAX(CGRectGetMinX(bounds), floor(CGRectGetMinX(visible) / step) * step);
  CGFloat y = MAX(CGRectGetMinY(bounds), floor(CGRectGetMinY(visible) / step) * step);
  CGFloat right = MIN(CGRectGetMaxX(bounds), ceil(CGRectGetMaxX(visible) / step) * step);
  CGFloat bottom = MIN(CGRectGetMaxY(bounds), ceil(CGRectGetMaxY(visible) / step) * step);
  return CGRectMake(x, y, right - x, bottom - y);
}

// Native components keep ownership of their own mask. Each mask in this chain
// intersects an additional clip inherited from a flattened Fabric ancestor.
@interface RCTSkiaClipLayer : CAShapeLayer
@property (nonatomic, strong) CALayer *componentMask;
@property (nonatomic, copy) NSArray<UIBezierPath *> *paths;
@end
@implementation RCTSkiaClipLayer
@end

static UIBezierPath *cornerPath(CGRect r, const CGFloat *radii)
{
  CGFloat left = CGRectGetMinX(r), right = CGRectGetMaxX(r);
  CGFloat top = CGRectGetMinY(r), bottom = CGRectGetMaxY(r);
  CGFloat a = radii[0], b = radii[1], c = radii[2], d = radii[3];
  UIBezierPath *path = [UIBezierPath bezierPath];
  [path moveToPoint:CGPointMake(left + a, top)];
  const CGPoint centers[] = {
      {right - b, top + b}, {right - c, bottom - c}, {left + d, bottom - d}, {left + a, top + a}};
  const CGFloat sizes[] = {b, c, d, a};
  for (int i = 0; i < 4; ++i) {
    CGFloat start = (i - 1) * M_PI_2;
    [path addLineToPoint:CGPointMake(centers[i].x + sizes[i] * cos(start), centers[i].y + sizes[i] * sin(start))];
    if (sizes[i] > 0)
      [path addArcWithCenter:centers[i] radius:sizes[i] startAngle:start endAngle:start + M_PI_2 clockwise:YES];
  }
  [path closePath];
  return path;
}

@interface RCTSkiaAccessibilityElement : UIAccessibilityElement
@property (nonatomic) int surface;
@property (nonatomic) int nodeTag;
@property (nonatomic) int flags;
@end

@implementation RCTSkiaAccessibilityElement
- (BOOL)accessibilityActivate
{
  return (_flags & skia::Clickable) && skia::performSemanticAction(_surface, _nodeTag, skia::Clickable);
}
- (BOOL)accessibilityScroll:(UIAccessibilityScrollDirection)direction
{
  bool forward = direction == UIAccessibilityScrollDirectionDown || direction == UIAccessibilityScrollDirectionRight;
  bool backward = direction == UIAccessibilityScrollDirectionUp || direction == UIAccessibilityScrollDirectionLeft;
  int action = forward ? skia::ScrollForward : skia::ScrollBackward;
  return (forward || backward) && (_flags & action) && skia::performSemanticAction(_surface, _nodeTag, action);
}
@end

// Keep the component's own layer values separate from the flattened ancestors.
@interface RCTSkiaNativeLayerState : NSObject
@property CGFloat zPosition;
@property float opacity;
@property float projectedOpacity;
@property CATransform3D transform;
@property CATransform3D projectedTransform;
@end
@implementation RCTSkiaNativeLayerState
@end

@interface RCTSkiaScene () <UIGestureRecognizerDelegate>
- (void)displayFrame;
- (void)displaySurface;
@end

@interface RCTSkiaDisplayLinkTarget : NSObject
@property (nonatomic, weak) RCTSkiaScene *scene;
@end

@implementation RCTSkiaDisplayLinkTarget
- (void)displayLinkDidFire:(CADisplayLink *)link
{
  [_scene displaySurface];
}
@end

static NSHashTable<RCTSkiaScene *> *gestureScenes;

@interface RCTSkiaInputFrame : NSObject {
 @public
  skia::HitFrameHandle geometry;
  CFTimeInterval presented;
  BOOL pending;
}
@end
@implementation RCTSkiaInputFrame
@end

@implementation RCTSkiaScene {
  UIPanGestureRecognizer *_embeddedPan;
  CGPoint _embeddedStart;
  CGPoint _embeddedTranslation;
  __weak RCTSkiaInputFrame *_embeddedStartFrame;
  NSTimeInterval _embeddedStartTime;
  BOOL _embeddedDragging;
  __weak UIView *_root;
  __weak RCTComponentViewRegistry *_registry;
  int _surface;
  int _host;
  __weak RCTSkiaScene *_surfaceScene;
  RCTSkiaScrollViewport *_scrollViewport;
  NSMutableDictionary<NSNumber *, RCTSkiaScene *> *_contentScenes;
  NSMutableDictionary<NSNumber *, RCTSkiaRasterLayer *> *_layers;
  NSMutableDictionary<NSNumber *, RCTSkiaAccessibilityElement *> *_elements;
  NSMapTable<CALayer *, RCTSkiaNativeLayerState *> *_nativeLayers;
  NSHashTable<CALayer *> *_clippedLayers;
  NSHashTable<CALayer *> *_frameClips;
  CADisplayLink *_displayLink;
  RCTSkiaMetalRenderer *_metal;
  BOOL _drawingMetal;
  NSMutableArray<RCTSkiaInputFrame *> *_inputFrames;
  NSMapTable<UITouch *, RCTSkiaInputFrame *> *_touchFrames;
  NSMutableArray<RCTSkiaNativeTouchGeometry *> *_nativeInput;
  NSMapTable<UITouch *, RCTSkiaNativeTouchGeometry *> *_nativeTouches;
}

- (instancetype)initWithRoot:(UIView *)root
                    registry:(RCTComponentViewRegistry *)registry
                   surfaceId:(int)surfaceId
                    useMetal:(BOOL)useMetal
{
  return [self initWithRoot:root registry:registry surfaceId:surfaceId host:surfaceId useMetal:useMetal];
}

- (instancetype)initWithRoot:(UIView *)root
                    registry:(RCTComponentViewRegistry *)registry
                   surfaceId:(int)surfaceId
                        host:(int)host
                    useMetal:(BOOL)useMetal
{
  if ((self = [super init])) {
    _host = host;
    if (!gestureScenes)
      gestureScenes = [NSHashTable weakObjectsHashTable];
    [gestureScenes addObject:self];
    _root = root;
    _embeddedPan = [[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(handleEmbeddedPan:)];
    _embeddedPan.maximumNumberOfTouches = 1;
    _embeddedPan.delaysTouchesBegan = NO;
    _embeddedPan.delegate = self;
    [root addGestureRecognizer:_embeddedPan];
    _inputFrames = [NSMutableArray new];
    _nativeInput = [NSMutableArray new];
    _nativeTouches = [NSMapTable weakToStrongObjectsMapTable];
    _touchFrames = [NSMapTable weakToStrongObjectsMapTable];
    _registry = registry;
    _surface = surfaceId;
    _metal = useMetal ? [RCTSkiaMetalRenderer renderer] : nil;
    _nativeLayers = [NSMapTable weakToStrongObjectsMapTable];
    _clippedLayers = [NSHashTable weakObjectsHashTable];
    _layers = [NSMutableDictionary new];
    _elements = [NSMutableDictionary new];
    if (host != surfaceId)
      return self;
    _contentScenes = [NSMutableDictionary new];
    __weak RCTSkiaScene *weakSelf = self;
    skia::attach(
        surfaceId,
        [weakSelf] {
          dispatch_async(dispatch_get_main_queue(), ^{
            [weakSelf invalidate];
          });
        },
        loadImage);
  }
  return self;
}

- (int)surfaceId
{
  return _surface;
}

- (void)updateContentHosts
{
  const auto hosts = skia::nativeContentHosts(_surface);
  if (hosts.empty() && !_contentScenes.count)
    return;
  NSMutableDictionary *next = [NSMutableDictionary dictionaryWithCapacity:hosts.size()];
  for (int host : hosts) {
    RCTViewComponentView *view = (RCTViewComponentView *)[_registry findComponentViewWithTag:host];
    if (![view isKindOfClass:RCTViewComponentView.class])
      continue;
    RCTSkiaScene *scene = _contentScenes[@(host)];
    if (scene.gestureHost != view) {
      [scene stop];
      scene = [[RCTSkiaScene alloc] initWithRoot:view
                                        registry:_registry
                                       surfaceId:_surface
                                            host:host
                                        useMetal:_metal != nil];
      scene->_surfaceScene = self;
      __weak RCTSkiaScene *owner = self;
      scene->_scrollViewport = [[RCTSkiaScrollViewport alloc] initWithView:view
                                                                invalidate:^{
                                                                  [owner invalidate];
                                                                }];
      view.skiaScene = scene;
    }
    next[@(host)] = scene;
  }
  for (NSNumber *host in _contentScenes)
    if (!next[host])
      [_contentScenes[host] stop];
  _contentScenes = next;
}

+ (BOOL)clipMask:(CALayer *)mask containsLocalPoint:(CGPoint)point
{
  if ([mask isKindOfClass:RCTSkiaClipLayer.class]) {
    for (UIBezierPath *path in ((RCTSkiaClipLayer *)mask).paths) {
      if (![path containsPoint:point]) {
        return NO;
      }
    }
  }
  return YES;
}

+ (instancetype)sceneContainingView:(UIView *)view withinRoot:(UIView *)root
{
  if (!gestureScenes.count)
    return nil;
  for (; view; view = view.superview) {
    if ([view isKindOfClass:RCTViewComponentView.class]) {
      RCTSkiaScene *scene = ((RCTViewComponentView *)view).skiaScene;
      if (scene)
        return scene;
    }
    if (view == root)
      break;
  }
  return nil;
}

- (RCTSkiaScene *)sceneForVirtualTag:(int)tag
{
  if (!skia::virtualProps(_surface, tag))
    return nil;
  int ancestor = skia::nativeResponderHost(_surface, tag);
  UIView *view = [_registry findComponentViewWithTag:ancestor];
  return [RCTSkiaScene sceneContainingView:view withinRoot:_root];
}

+ (instancetype)sceneForGestureTag:(NSNumber *)tag
{
  for (RCTSkiaScene *surface in gestureScenes) {
    if (surface->_host == surface->_surface) {
      RCTSkiaScene *scene = [surface sceneForVirtualTag:tag.intValue];
      if (scene)
        return scene;
    }
  }
  return nil;
}

- (UIView *)gestureHost
{
  return _root;
}

- (BOOL)resolveGestureTag:(NSNumber *)tag
                  atPoint:(CGPoint)point
                transform:(CGAffineTransform *)transform
                   bounds:(CGRect *)bounds
{
  auto path = skia::gesturePath(_surface, _host, {point.x, point.y}, 1);
  for (size_t i = 0; i + 12 <= path.size(); i += 12) {
    if (path[i] != tag.intValue)
      continue;
    *bounds = CGRectMake(0, 0, path[i + 1], path[i + 2]);
    *transform = CGAffineTransformMake(
        scalar(path, i + 3),
        scalar(path, i + 6),
        scalar(path, i + 4),
        scalar(path, i + 7),
        scalar(path, i + 5),
        scalar(path, i + 8));
    return YES;
  }
  return NO;
}

- (void)restoreNativeLayer:(CALayer *)layer
{
  RCTSkiaNativeLayerState *original = [_nativeLayers objectForKey:layer];
  if (!original)
    return;
  layer.zPosition = original.zPosition;
  if (layer.opacity == original.projectedOpacity)
    layer.opacity = original.opacity;
  if (CATransform3DEqualToTransform(layer.transform, original.projectedTransform))
    layer.transform = original.transform;
  [_nativeLayers removeObjectForKey:layer];
  [self removeSceneClip:layer];
  [_clippedLayers removeObject:layer];
}

+ (BOOL)prepareToRecycleComponentView:(UIView *)view
{
  BOOL reusable = YES;
  for (RCTSkiaScene *scene in gestureScenes) {
    for (RCTSkiaNativeTouchGeometry *capture in scene->_nativeInput.copy) {
      if (capture.view == view || [capture.view isDescendantOfView:view]) {
        reusable = NO;
        [capture restore];
        for (UITouch *touch in scene->_nativeTouches.keyEnumerator.allObjects) {
          if ([scene->_nativeTouches objectForKey:touch] == capture)
            [scene->_nativeTouches removeObjectForKey:touch];
        }
        [scene->_nativeInput removeObject:capture];
      }
    }
    [scene restoreNativeLayer:view.layer];
  }
  if ([view isKindOfClass:RCTViewComponentView.class]) {
    RCTSkiaScene *scene = ((RCTViewComponentView *)view).skiaScene;
    if (scene && scene->_host != scene->_surface)
      [scene stop];
  }
  return reusable;
}

- (BOOL)gestureRecognizer:(UIGestureRecognizer *)recognizer shouldReceiveTouch:(UITouch *)touch
{
  if ([RCTSkiaScene sceneContainingView:touch.view withinRoot:_root] != self)
    return NO;
  // An enabled native scroll view owns its pan. A disabled one may be sized
  // to its entire document inside a virtual scroll view.
  BOOL hasDisabledScroll = NO;
  for (UIView *view = touch.view; view && view != _root; view = view.superview) {
    if ([view isKindOfClass:UIScrollView.class]) {
      if (((UIScrollView *)view).scrollEnabled)
        return NO;
      hasDisabledScroll = YES;
    }
  }
  if (hasDisabledScroll && recognizer.numberOfTouches == 0) {
    _embeddedStart = [touch locationInView:_root];
    _embeddedStartTime = touch.timestamp;
  }
  return hasDisabledScroll;
}

- (BOOL)gestureRecognizerShouldBegin:(UIGestureRecognizer *)recognizer
{
  CGPoint delta = [_embeddedPan translationInView:_root];
  _embeddedTranslation = delta;
  facebook::react::Point start{_embeddedStart.x, _embeddedStart.y};
  RCTSkiaInputFrame *frame = [self frameAtTime:_embeddedStartTime];
  _embeddedStartFrame = frame;
  return frame && skia::canPanFromEmbeddedView(_surface, _host, start, {delta.x, delta.y}, frame->geometry);
}

- (void)handleEmbeddedPan:(UIPanGestureRecognizer *)pan
{
  CGPoint delta = [pan translationInView:_root];
  if (pan.state == UIGestureRecognizerStateBegan) {
    // UIKit can reset the translation on recognition, even for a pan whose
    // entire displacement was delivered before the first action.
    _embeddedTranslation.x -= delta.x;
    _embeddedTranslation.y -= delta.y;
    facebook::react::Point start{_embeddedStart.x, _embeddedStart.y};
    RCTSkiaInputFrame *frame = _embeddedStartFrame;
    _embeddedStartFrame = nil;
    _embeddedDragging = frame &&
        skia::touch(
            _surface, _host, skia::TouchPhase::Start, start, start, _embeddedStartTime * 1000, true, frame->geometry) ==
            skia::TouchResult::EmbeddedScrollCandidate;
  }
  if (!_embeddedDragging)
    return;
  auto phase = skia::TouchPhase::Move;
  if (pan.state == UIGestureRecognizerStateEnded)
    phase = skia::TouchPhase::End;
  else if (pan.state == UIGestureRecognizerStateCancelled || pan.state == UIGestureRecognizerStateFailed)
    phase = skia::TouchPhase::Cancel;
  facebook::react::Point point{
      _embeddedStart.x + _embeddedTranslation.x + delta.x, _embeddedStart.y + _embeddedTranslation.y + delta.y};
  skia::touch(_surface, _host, phase, point, point, CACurrentMediaTime() * 1000);
  if (phase != skia::TouchPhase::Move)
    _embeddedDragging = NO;
}

- (void)stop
{
  [_root removeGestureRecognizer:_embeddedPan];
  _scrollViewport = nil;
  [_displayLink invalidate];
  _displayLink = nil;
  [_metal removeLayers];
  _metal = nil;
  [gestureScenes removeObject:self];
  if (_host == _surface) {
    for (RCTSkiaScene *child in _contentScenes.allValues)
      [child stop];
    [_contentScenes removeAllObjects];
    skia::detach(_surface);
  }
  if ([_root isKindOfClass:RCTViewComponentView.class] && ((RCTViewComponentView *)_root).skiaScene == self)
    ((RCTViewComponentView *)_root).skiaScene = nil;
  [self endNativeTouches:nil];
  for (CALayer *layer in _nativeLayers.keyEnumerator.allObjects)
    [self restoreNativeLayer:layer];
  _root.accessibilityElements = nil;
  [_elements removeAllObjects];
  for (CALayer *layer in _clippedLayers)
    [self removeSceneClip:layer];
  [_clippedLayers removeAllObjects];
  [_inputFrames removeAllObjects];
  [_touchFrames removeAllObjects];
  _root = nil;
  [self removeRasterLayers];
}

- (void)removeRasterLayers
{
  for (CALayer *layer in _layers.allValues)
    [layer removeFromSuperlayer];
  [_layers removeAllObjects];
}

- (void)dealloc
{
  [_displayLink invalidate];
}

- (void)invalidate
{
  if (_surfaceScene) {
    [_surfaceScene invalidate];
    return;
  }
  if (!_root)
    return;
  if (!_displayLink) {
    RCTSkiaDisplayLinkTarget *target = [RCTSkiaDisplayLinkTarget new];
    target.scene = self;
    UIScreen *screen = _root.window.screen ?: UIScreen.mainScreen;
    _displayLink = [screen displayLinkWithTarget:target selector:@selector(displayLinkDidFire:)];
    [_displayLink addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
  }
  _displayLink.paused = NO;
}

// A tile belongs to the nearest embedded UIView. Its position in that layer's sibling
// order follows Fabric paint order, including ordinary content above native children.
- (void)drawEntries:(const std::vector<int32_t> &)entries
               from:(size_t)index
                end:(size_t)end
              owner:(UIView *)owner
          transform:(CGAffineTransform)parent
               clip:(CGRect)clip
              paths:(NSArray<UIBezierPath *> *)paths
            opacity:(CGFloat)opacity
              scale:(CGFloat)scale
               live:(NSMutableSet<NSNumber *> *)live
              order:(NSInteger *)order
{
  while (index < end) {
    size_t next = entries[index];
    int tag = entries[index + 1], mode = entries[index + 2], revision = entries[index + 3];
    auto get = [&](int n) { return scalar(entries, index + n); };
    CGRect bounds = CGRectMake(0, 0, get(5), get(6));
    auto local = CGAffineTransformMake(get(14), get(17), get(15), get(18), get(16), get(19));
    auto world = CGAffineTransformConcat(local, parent);
    size_t childrenStart = index + skia::frameEntryWords(mode);
    CGRect paintBounds = mode == skia::RasterWithPaintBounds ? CGRectMake(get(23), get(24), get(25), get(26)) : bounds;
    CGRect inOwner = CGRectApplyAffineTransform(bounds, world);
    CGFloat alpha = opacity * get(7);
    UIView *native = [_registry findComponentViewWithTag:tag];
    NSInteger z = ++*order;
    if (native && native != owner) {
      [_metal endBatch];
      CALayer *layer = native.layer;
      RCTSkiaNativeLayerState *state = [_nativeLayers objectForKey:layer];
      if (!state) {
        state = [RCTSkiaNativeLayerState new];
        state.zPosition = layer.zPosition;
        state.transform = layer.transform;
        state.opacity = layer.opacity;
        [_nativeLayers setObject:state forKey:layer];
      } else {
        if (!CATransform3DEqualToTransform(layer.transform, state.projectedTransform))
          state.transform = layer.transform;
        if (layer.opacity != state.projectedOpacity)
          state.opacity = layer.opacity;
      }
      CGAffineTransform linear = CGAffineTransformMake(parent.a, parent.b, parent.c, parent.d, 0, 0);
      state.projectedTransform = CATransform3DConcat(state.transform, CATransform3DMakeAffineTransform(linear));
      state.projectedOpacity = state.opacity * opacity;
      layer.transform = state.projectedTransform;
      layer.opacity = state.projectedOpacity;
      layer.zPosition = z;
      if (native.superview == owner && !CGRectIsEmpty(bounds)) {
        CGPoint center = CGPointApplyAffineTransform(CGPointMake(CGRectGetMidX(bounds), CGRectGetMidY(bounds)), world);
        native.center = center;
      }
      if (native.superview == owner && fabs(world.a * world.d - world.b * world.c) > 1e-10) {
        [self applyClips:paths toLayer:native.layer local:CGAffineTransformInvert(world)];
      }
      if (mode != 2) {
        NSInteger childOrder = 0;
        [self drawEntries:entries
                     from:childrenStart
                      end:next
                    owner:native
                transform:CGAffineTransformIdentity
                     clip:CGRectIntersection(native.bounds, [native convertRect:clip fromView:owner])
                    paths:@[]
                  opacity:1
                    scale:scale
                     live:live
                    order:&childOrder];
      }
      [_metal endBatch];
      index = next;
      continue;
    }
    CGRect visible = CGRectIntersection(clip, CGRectApplyAffineTransform(paintBounds, world));
    if ((mode == 1 || mode == skia::RasterWithPaintBounds) && !CGRectIsEmpty(visible) && alpha > 0 &&
        fabs(world.a * world.d - world.b * world.c) > 1e-10) {
      if (_drawingMetal) {
        [_metal addTag:tag revision:revision owner:owner z:z transform:world clip:visible paths:paths opacity:alpha];
      } else {
        CGRect crop =
            CGRectIntersection(paintBounds, CGRectApplyAffineTransform(visible, CGAffineTransformInvert(world)));
        CGRect pixels = CGRectIntegral(CGRectApplyAffineTransform(crop, CGAffineTransformMakeScale(scale, scale)));
        if (!CGRectIsEmpty(pixels)) {
          NSNumber *key = @(tag);
          [live addObject:key];
          RCTSkiaRasterLayer *layer = _layers[key];
          if (!layer) {
            layer = [RCTSkiaRasterLayer layer];
            _layers[key] = layer;
          }
          if (layer.superlayer != owner.layer)
            [owner.layer addSublayer:layer];
          if (!layer.contents || layer.rasterRevision != revision || layer.rasterScale != scale ||
              !CGRectContainsRect(layer.rasterBounds, pixels)) {
            CGRect rasterBounds =
                CGRectIntegral(CGRectApplyAffineTransform(paintBounds, CGAffineTransformMakeScale(scale, scale)));
            CGRect raster = retainedRasterBounds(pixels, rasterBounds);
            layer.contents = nil;
            CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
            CGContextRef ctx = CGBitmapContextCreate(
                nullptr,
                raster.size.width,
                raster.size.height,
                8,
                0,
                rgb,
                kCGBitmapByteOrder32Big | kCGImageAlphaPremultipliedLast);
            CGColorSpaceRelease(rgb);
            if (ctx) {
              if (skia::rasterNode(
                      _surface,
                      tag,
                      revision,
                      CGBitmapContextGetData(ctx),
                      raster.size.width,
                      raster.size.height,
                      CGBitmapContextGetBytesPerRow(ctx),
                      scale,
                      raster.origin.x,
                      raster.origin.y)) {
                CGImageRef image = CGBitmapContextCreateImage(ctx);
                if (image) {
                  layer.contents = (__bridge id)image;
                  CGImageRelease(image);
                  os_signpost_event_emit(
                      renderLog(),
                      OS_SIGNPOST_ID_EXCLUSIVE,
                      "Raster pixels",
                      "surface=%d tag=%d pixels=%llu",
                      (int)_surface,
                      (int)tag,
                      (unsigned long long)raster.size.width * (unsigned long long)raster.size.height);
                  layer.rasterBounds = raster;
                  layer.rasterRevision = revision;
                  layer.rasterScale = scale;
                }
              }
              CGContextRelease(ctx);
            }
          }
          if (layer.contents) {
            CGRect raster = layer.rasterBounds;
            layer.contentsRect = CGRectMake(
                (pixels.origin.x - raster.origin.x) / raster.size.width,
                (pixels.origin.y - raster.origin.y) / raster.size.height,
                pixels.size.width / raster.size.width,
                pixels.size.height / raster.size.height);
          }
          CGRect points = CGRectApplyAffineTransform(pixels, CGAffineTransformMakeScale(1 / scale, 1 / scale));
          layer.anchorPoint = CGPointZero;
          layer.bounds = CGRectMake(0, 0, points.size.width, points.size.height);
          layer.position = CGPointApplyAffineTransform(points.origin, world);
          layer.affineTransform = CGAffineTransformMake(world.a, world.b, world.c, world.d, 0, 0);
          layer.zPosition = z;
          layer.opacity = alpha;
          auto ownerToTile = CGAffineTransformConcat(
              CGAffineTransformInvert(world), CGAffineTransformMakeTranslation(-points.origin.x, -points.origin.y));
          [self applyClips:paths toLayer:layer local:ownerToTile];
        }
      }
    }
    NSArray *childPaths = paths;
    if (entries[index + 4] && next > childrenStart) {
      CGFloat radii[] = {get(10), get(11), get(12), get(13)};
      CGFloat factor = 1;
      auto fit = [&](CGFloat sum, CGFloat side) {
        if (sum > 0)
          factor = MIN(factor, side / sum);
      };
      fit(radii[0] + radii[1], bounds.size.width);
      fit(radii[3] + radii[2], bounds.size.width);
      fit(radii[0] + radii[3], bounds.size.height);
      fit(radii[1] + radii[2], bounds.size.height);
      for (CGFloat &radius : radii)
        radius *= factor;
      UIBezierPath *path = cornerPath(bounds, radii);
      [path applyTransform:world];
      childPaths = [paths arrayByAddingObject:path];
    }
    auto children = CGAffineTransformConcat(CGAffineTransformMakeTranslation(-get(8), -get(9)), world);
    [self drawEntries:entries
                 from:childrenStart
                  end:next
                owner:owner
            transform:children
                 clip:entries[index + 4] ? CGRectIntersection(clip, inOwner) : clip
                paths:childPaths
              opacity:alpha
                scale:scale
                 live:live
                order:order];
    index = next;
  }
}

- (void)updateAccessibility:(const std::vector<int32_t> &)entries root:(UIView *)root
{
  NSMutableDictionary *visible = [NSMutableDictionary new];
  for (const auto &node : skia::semantics(_surface, _host)) {
    CGRect frame =
        CGRectMake(node.bounds.origin.x, node.bounds.origin.y, node.bounds.size.width, node.bounds.size.height);
    if (!CGRectIntersectsRect(frame, root.bounds))
      continue;
    NSNumber *tag = @(node.tag);
    RCTSkiaAccessibilityElement *element = _elements[tag];
    if (!element)
      element = [[RCTSkiaAccessibilityElement alloc] initWithAccessibilityContainer:root];
    element.surface = _surface;
    element.nodeTag = node.tag;
    element.flags = node.flags;
    element.accessibilityLabel = @(node.label.c_str());
    element.accessibilityHint = @(node.hint.c_str());
    element.accessibilityIdentifier = @(node.identifier.c_str());
    UIAccessibilityTraits traits = RCTUIAccessibilityTraitsFromAccessibilityTraits(node.traits);
    if (node.flags & skia::Text)
      traits |= UIAccessibilityTraitStaticText;
    if (node.flags & skia::Disabled)
      traits |= UIAccessibilityTraitNotEnabled;
    if (node.flags & skia::Selected)
      traits |= UIAccessibilityTraitSelected;
    element.accessibilityTraits = traits;
    element.accessibilityFrameInContainerSpace = frame;
    visible[tag] = element;
  }
  NSMutableArray *ordered = [NSMutableArray new];
  for (size_t i = 1; i < entries.size(); i += skia::frameEntryWords(entries[i + 2])) {
    const int tag = entries[i + 1];
    if (visible[@(tag)])
      [ordered addObject:visible[@(tag)]];
    else if (entries[i + 2] == 2) {
      UIView *view = [_registry findComponentViewWithTag:tag];
      if (view)
        [ordered addObject:view];
    }
  }
  _elements = visible;
  if (![root.accessibilityElements isEqualToArray:ordered])
    root.accessibilityElements = ordered;
}

- (UIAccessibilityElement *)accessibilityElementForTag:(int)tag
{
  UIView *root = _root;
  if (!root)
    return nil;
  // An event can follow a mount before the next display link updates the accessibility container.
  [self updateAccessibility:skia::accessibilityFrame(_surface, _host) root:root];
  UIAccessibilityElement *element = _elements[@(tag)];
  if (!element && _contentScenes.count) {
    RCTSkiaScene *owner = [self sceneForVirtualTag:tag];
    if (owner && owner != self)
      return [owner accessibilityElementForTag:tag];
  }
  return element;
}

- (void)removeSceneClip:(CALayer *)layer
{
  if (![layer.mask isKindOfClass:RCTSkiaClipLayer.class])
    return;
  RCTSkiaClipLayer *clip = (RCTSkiaClipLayer *)layer.mask;
  CALayer *last = clip;
  while (last.mask && last.mask != clip.componentMask)
    last = last.mask;
  last.mask = nil;
  layer.mask = clip.componentMask;
}

- (void)applyClips:(NSArray<UIBezierPath *> *)clips toLayer:(CALayer *)layer local:(CGAffineTransform)local
{
  CGRect b = layer.bounds;
  NSMutableArray<UIBezierPath *> *paths = [NSMutableArray new];
  for (UIBezierPath *clip in clips) {
    UIBezierPath *path = [clip copy];
    [path applyTransform:local];
    // Ancestor clips are convex. The four corners suffice for full containment.
    if ([path containsPoint:CGPointMake(CGRectGetMinX(b), CGRectGetMinY(b))] &&
        [path containsPoint:CGPointMake(CGRectGetMaxX(b), CGRectGetMinY(b))] &&
        [path containsPoint:CGPointMake(CGRectGetMaxX(b), CGRectGetMaxY(b))] &&
        [path containsPoint:CGPointMake(CGRectGetMinX(b), CGRectGetMaxY(b))])
      continue;
    [paths addObject:path];
  }
  if (!paths.count) {
    [self removeSceneClip:layer];
    return;
  }
  [_frameClips addObject:layer];
  RCTSkiaClipLayer *old = (RCTSkiaClipLayer *)layer.mask;
  if ([old isKindOfClass:RCTSkiaClipLayer.class] && CGRectEqualToRect(old.frame, b) && paths.count == old.paths.count) {
    BOOL same = YES;
    for (NSUInteger i = 0; i < paths.count && same; ++i)
      same = CGPathEqualToPath(paths[i].CGPath, old.paths[i].CGPath);
    if (same)
      return;
  }
  [self removeSceneClip:layer];
  RCTSkiaClipLayer *first = [RCTSkiaClipLayer layer];
  first.paths = paths;
  first.componentMask = layer.mask;
  layer.mask = nil;
  CAShapeLayer *mask = first;
  for (UIBezierPath *path in paths) {
    mask.frame = b;
    mask.path = path.CGPath;
    if (path != paths.lastObject) {
      CAShapeLayer *next = [CAShapeLayer layer];
      mask.mask = next;
      mask = next;
    }
  }
  mask.mask = first.componentMask;
  layer.mask = first;
}

// A Fabric mount can move a control before the next display-link callback.
- (void)willMount
{
  [self willUpdateNativeGeometry];
  for (RCTSkiaScene *child in _contentScenes.allValues)
    [child willUpdateNativeGeometry];
}

- (void)didMount
{
  [self updateContentHosts];
  [self didUpdateNativeGeometry];
  for (RCTSkiaScene *child in _contentScenes.allValues)
    [child didUpdateNativeGeometry];
  [self invalidate];
}

- (void)willUpdateNativeGeometry
{
  for (RCTSkiaNativeTouchGeometry *capture in _nativeInput)
    [capture restore];
}

- (void)didUpdateNativeGeometry
{
  for (RCTSkiaNativeTouchGeometry *capture in _nativeInput)
    [capture applyInRoot:_root];
}

- (void)endNativeTouches:(NSSet<UITouch *> *)touches
{
  if (touches == nil)
    [_nativeTouches removeAllObjects];
  else
    for (UITouch *touch in touches) {
      [_nativeTouches removeObjectForKey:touch];
      [_touchFrames removeObjectForKey:touch];
    }
  // UIKit delivers control actions after recognizers see the same event.
  for (RCTSkiaNativeTouchGeometry *capture in _nativeInput.copy) {
    if (![[_nativeTouches.objectEnumerator allObjects] containsObject:capture]) {
      [capture restore];
      [_nativeInput removeObject:capture];
    }
  }
}

- (void)observeNativeTouches:(NSSet<UITouch *> *)touches
{
  for (UITouch *touch in touches) {
    for (RCTSkiaNativeTouchGeometry *capture in _nativeInput) {
      if (touch.view == capture.view || [touch.view isDescendantOfView:capture.view]) {
        [_nativeTouches setObject:capture forKey:touch];
        [capture applyInRoot:_root];
        break;
      }
    }
  }
}

- (void)captureView:(UIView *)view target:(const skia::TouchTarget &)target touch:(UITouch *)touch
{
  for (RCTSkiaNativeTouchGeometry *active in _nativeInput)
    if (active.view == view) {
      if (touch)
        [_nativeTouches setObject:active forKey:touch];
      return;
    }
  const auto &m = target.pageToLocal;
  const simd_double3x3 pageToLocal = simd_matrix(
      simd_make_double3(m[0], m[3], m[6]), simd_make_double3(m[1], m[4], m[7]), simd_make_double3(m[2], m[5], m[8]));
  RCTSkiaNativeTouchGeometry *capture = [[RCTSkiaNativeTouchGeometry alloc] initWithView:view
                                                                             localToRoot:simd_inverse(pageToLocal)];
  [_nativeInput addObject:capture];
  if (touch)
    [_nativeTouches setObject:capture forKey:touch];
  [capture applyInRoot:_root];
  // Some hit tests (for example accessibility queries) never start a stream.
  __weak RCTSkiaScene *owner = self;
  dispatch_async(dispatch_get_main_queue(), ^{
    RCTSkiaScene *scene = owner;
    if (scene && ![[scene->_nativeTouches.objectEnumerator allObjects] containsObject:capture]) {
      [capture restore];
      [scene->_nativeInput removeObject:capture];
    }
  });
}

- (RCTSkiaInputFrame *)frameAtTime:(CFTimeInterval)time
{
  RCTSkiaInputFrame *fallback = _inputFrames.lastObject;
  for (RCTSkiaInputFrame *frame in _inputFrames.reverseObjectEnumerator) {
    if (!frame->pending && frame->presented == 0)
      break;
    if (frame->presented > 0 && frame->presented <= time)
      return frame;
  }
  return fallback;
}

- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event defaultView:(UIView *)view
{
  UITouch *finger = nil;
  for (UITouch *touch in event.allTouches) {
    if (touch.phase == UITouchPhaseBegan && CGPointEqualToPoint([touch locationInView:_root], point)) {
      finger = touch;
      break;
    }
  }
  RCTSkiaInputFrame *frame = finger ? [_touchFrames objectForKey:finger] : nil;
  if (!frame)
    frame = event.timestamp > 0 ? [self frameAtTime:(finger ? finger.timestamp : event.timestamp)]
                                : _inputFrames.lastObject;
  if (!frame)
    return view;
  const auto target = skia::resolveTouchTarget(_surface, _host, {point.x, point.y}, frame->geometry);
  if (target.kind == skia::TouchTargetKind::Virtual || target.kind == skia::TouchTargetKind::Retired) {
    if (finger)
      [_touchFrames setObject:frame forKey:finger];
    return _root;
  }
  if (target.kind == skia::TouchTargetKind::Embedded) {
    UIView *native = [_registry findComponentViewWithTag:target.tag];
    if ([native isDescendantOfView:_root]) {
      CGPoint local = CGPointMake(target.localPoint.x, target.localPoint.y);
      local.x += native.bounds.origin.x;
      local.y += native.bounds.origin.y;
      UIView *child = [native hitTest:local withEvent:event];
      if (child) {
        if (event.type == UIEventTypeTouches && event.timestamp > 0)
          [self captureView:native target:target touch:finger];
        return child;
      }
    }
  }
  return view;
}

- (BOOL)beginVirtualTouch:(UITouch *)touch pagePoint:(CGPoint)page
{
  RCTSkiaInputFrame *frame = [_touchFrames objectForKey:touch] ?: [self frameAtTime:touch.timestamp];
  [_touchFrames removeObjectForKey:touch];
  if (!frame)
    return NO;
  CGPoint point = [touch locationInView:_root];
  CGPoint screen = [touch locationInView:nil];
  return skia::touch(
             _surface,
             _host,
             skia::TouchPhase::Start,
             {point.x, point.y},
             {screen.x, screen.y},
             touch.timestamp * 1000,
             false,
             frame->geometry,
             {page.x, page.y}) != skia::TouchResult::Ignored;
}

- (void)displaySurface
{
  [self displayFrame];
  for (RCTSkiaScene *child in _contentScenes.allValues)
    [child displayFrame];
}

- (void)displayFrame
{
  _displayLink.paused = YES;
  UIView *root = _root;
  if (!root)
    return;
  // Native pagers can retain an unmounted page between presentations.
  if (_scrollViewport && !root.window) {
    [_metal removeLayers];
    [self removeRasterLayers];
    [_inputFrames removeAllObjects];
    return;
  }
  skia::HitFrameHandle geometry;
  auto entries = skia::frame(_surface, _host, geometry);
  if (entries.empty()) {
    [_inputFrames removeAllObjects];
    return;
  }
  [self willUpdateNativeGeometry];
  CGFloat scale = root.window.screen.scale ?: UIScreen.mainScreen.scale;
  NSMutableSet *live = [NSMutableSet new];
  NSInteger order = 0;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  _frameClips = [NSHashTable weakObjectsHashTable];
  _drawingMetal = _metal && root.window;
  if (_drawingMetal)
    [_metal beginFrame];
  else
    [_metal removeLayers];
  auto draw = [&] {
    [self drawEntries:entries
                 from:1
                  end:entries.size()
                owner:root
            transform:CGAffineTransformIdentity
                 clip:(_scrollViewport ? [_scrollViewport rasterBounds] : root.bounds)paths:@[]
              opacity:1
                scale:scale
                 live:live
                order:&order];
  };
  draw();
  RCTSkiaInputFrame *frame = _inputFrames.lastObject;
  void (^presented)(CFTimeInterval) = nil;
  if (!frame || frame->geometry != geometry || (_drawingMetal && !frame->pending && frame->presented == 0) ||
      (!_drawingMetal && (frame->pending || frame->presented > 0))) {
    frame = [RCTSkiaInputFrame new];
    frame->geometry = std::move(geometry);
    frame->pending = _drawingMetal;
    if (_inputFrames.count == 8)
      [_inputFrames removeObjectAtIndex:0];
    [_inputFrames addObject:frame];
    if (_drawingMetal) {
      __weak RCTSkiaInputFrame *weakFrame = frame;
      presented = ^(CFTimeInterval time) {
        RCTSkiaInputFrame *completed = weakFrame;
        if (completed) {
          completed->presented = time;
          completed->pending = NO;
        }
      };
    }
  }
  if (_drawingMetal && ![_metal presentSurface:_surface root:root scale:scale presented:presented]) {
    auto fallbackGeometry = frame->geometry;
    [_inputFrames removeAllObjects];
    frame = [RCTSkiaInputFrame new];
    frame->geometry = std::move(fallbackGeometry);
    [_inputFrames addObject:frame];
    [_metal removeLayers];
    _drawingMetal = NO;
    order = 0;
    draw();
  }
  for (NSNumber *tag in _layers.allKeys) {
    if (![live containsObject:tag]) {
      [_layers[tag] removeFromSuperlayer];
      [_layers removeObjectForKey:tag];
    }
  }
  for (CALayer *old in _clippedLayers)
    if (![_frameClips containsObject:old])
      [self removeSceneClip:old];
  _clippedLayers = _frameClips;
  _frameClips = nil;
  [self didUpdateNativeGeometry];
  [CATransaction commit];
  os_signpost_event_emit(
      renderLog(),
      OS_SIGNPOST_ID_EXCLUSIVE,
      "Present frame",
      "surface=%d backend=%{public}s",
      _surface,
      _drawingMetal ? "metal" : "cpu");
  [self updateAccessibility:entries root:root];
  if (entries.front())
    _displayLink.paused = NO;
}
@end
