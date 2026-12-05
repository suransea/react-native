/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import "RCTSkiaSurfaceView.h"
#import "../Mounting/RCTComponentViewRegistry.h"
#import "../RCTConversions.h"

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

float scalar(const std::vector<int32_t> &entries, size_t i)
{
  float value;
  memcpy(&value, &entries[i], sizeof(value));
  return value;
}
} // namespace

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

static NSHashTable<RCTSkiaScene *> *gestureScenes;

@implementation RCTSkiaScene {
  __weak UIView *_root;
  __weak RCTComponentViewRegistry *_registry;
  int _surface;
  NSMutableDictionary<NSNumber *, CALayer *> *_layers;
  NSMutableDictionary<NSNumber *, RCTSkiaAccessibilityElement *> *_elements;
  NSMapTable<CALayer *, RCTSkiaNativeLayerState *> *_nativeLayers;
  NSHashTable<CALayer *> *_clippedLayers;
  NSHashTable<CALayer *> *_frameClips;
  BOOL _scheduled;
}

- (instancetype)initWithRoot:(UIView *)root registry:(RCTComponentViewRegistry *)registry surfaceId:(int)surfaceId
{
  if ((self = [super init])) {
    if (!gestureScenes)
      gestureScenes = [NSHashTable weakObjectsHashTable];
    [gestureScenes addObject:self];
    _root = root;
    _registry = registry;
    _surface = surfaceId;
    _nativeLayers = [NSMapTable weakToStrongObjectsMapTable];
    _clippedLayers = [NSHashTable weakObjectsHashTable];
    _layers = [NSMutableDictionary new];
    _elements = [NSMutableDictionary new];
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

+ (instancetype)sceneForGestureTag:(NSNumber *)tag
{
  for (RCTSkiaScene *scene in gestureScenes) {
    if (skia::virtualProps(scene->_surface, tag.intValue))
      return scene;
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
  auto path = skia::gesturePath(_surface, _surface, {point.x, point.y}, 1);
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

+ (void)willRecycleComponentView:(UIView *)view
{
  for (RCTSkiaScene *scene in gestureScenes)
    [scene restoreNativeLayer:view.layer];
}

- (void)stop
{
  [gestureScenes removeObject:self];
  skia::detach(_surface);
  for (CALayer *layer in _nativeLayers.keyEnumerator.allObjects)
    [self restoreNativeLayer:layer];
  _root.accessibilityElements = nil;
  [_elements removeAllObjects];
  for (CALayer *layer in _clippedLayers)
    [self removeSceneClip:layer];
  [_clippedLayers removeAllObjects];
  _root = nil;
  for (CALayer *layer in _layers.allValues)
    [layer removeFromSuperlayer];
  [_layers removeAllObjects];
}

- (void)invalidate
{
  if (_scheduled || !_root)
    return;
  _scheduled = YES;
  __weak RCTSkiaScene *weakSelf = self;
  dispatch_async(dispatch_get_main_queue(), ^{
    [weakSelf displayFrame];
  });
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
    CGRect inOwner = CGRectApplyAffineTransform(bounds, world);
    CGFloat alpha = opacity * get(7);
    UIView *native = [_registry findComponentViewWithTag:tag];
    NSInteger z = ++*order;
    if (native && native != owner) {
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
                     from:index + 23
                      end:next
                    owner:native
                transform:CGAffineTransformIdentity
                     clip:native.bounds
                    paths:@[]
                  opacity:1
                    scale:scale
                     live:live
                    order:&childOrder];
      }
      index = next;
      continue;
    }
    CGRect visible = CGRectIntersection(clip, inOwner);
    if (mode == 1 && !CGRectIsEmpty(visible) && alpha > 0 && fabs(world.a * world.d - world.b * world.c) > 1e-10) {
      CGRect crop = CGRectIntersection(bounds, CGRectApplyAffineTransform(visible, CGAffineTransformInvert(world)));
      CGRect pixels = CGRectIntegral(CGRectApplyAffineTransform(crop, CGAffineTransformMakeScale(scale, scale)));
      if (!CGRectIsEmpty(pixels)) {
        NSNumber *key = @(tag);
        [live addObject:key];
        CALayer *layer = _layers[key];
        if (!layer) {
          layer = [CALayer layer];
          _layers[key] = layer;
        }
        if (layer.superlayer != owner.layer)
          [owner.layer addSublayer:layer];
        NSString *version = [NSString stringWithFormat:@"%d/%g/%@", revision, scale, NSStringFromCGRect(pixels)];
        if (![[layer valueForKey:@"sceneVersion"] isEqual:version]) {
          CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
          CGContextRef ctx = CGBitmapContextCreate(
              nullptr,
              pixels.size.width,
              pixels.size.height,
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
                    pixels.size.width,
                    pixels.size.height,
                    CGBitmapContextGetBytesPerRow(ctx),
                    scale,
                    pixels.origin.x,
                    pixels.origin.y)) {
              CGImageRef image = CGBitmapContextCreateImage(ctx);
              layer.contents = (__bridge id)image;
              CGImageRelease(image);
              [layer setValue:version forKey:@"sceneVersion"];
            }
            CGContextRelease(ctx);
          }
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
    NSArray *childPaths = paths;
    if (entries[index + 4] && next > index + 23) {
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
                 from:index + 23
                  end:next
                owner:owner
            transform:children
                 clip:entries[index + 4] ? visible : clip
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
  for (const auto &node : skia::semantics(_surface, _surface)) {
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
  for (size_t i = 1; i < entries.size(); i += 23) {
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

- (void)displayFrame
{
  _scheduled = NO;
  UIView *root = _root;
  if (!root)
    return;
  auto entries = skia::frame(_surface, _surface);
  if (entries.empty())
    return;
  CGFloat scale = root.window.screen.scale ?: UIScreen.mainScreen.scale;
  NSMutableSet *live = [NSMutableSet new];
  NSInteger order = 0;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  _frameClips = [NSHashTable weakObjectsHashTable];
  [self drawEntries:entries
               from:1
                end:entries.size()
              owner:root
          transform:CGAffineTransformIdentity
               clip:root.bounds
              paths:@[]
            opacity:1
              scale:scale
               live:live
              order:&order];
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
  [CATransaction commit];
  [self updateAccessibility:entries root:root];
  if (entries.front()) {
    __weak RCTSkiaScene *weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 60), dispatch_get_main_queue(), ^{
      [weakSelf invalidate];
    });
  }
}
@end
