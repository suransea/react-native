/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#import <UIKit/UIKit.h>

@class RCTComponentViewRegistry;

@interface RCTSkiaScene : NSObject
- (instancetype)initWithRoot:(UIView *)root registry:(RCTComponentViewRegistry *)registry surfaceId:(int)surfaceId;
+ (void)willRecycleComponentView:(UIView *)view;
+ (instancetype)sceneForGestureTag:(NSNumber *)tag;
@property (nonatomic, weak, readonly) UIView *gestureHost;
- (BOOL)resolveGestureTag:(NSNumber *)tag
                  atPoint:(CGPoint)point
                transform:(CGAffineTransform *)transform
                   bounds:(CGRect *)bounds;
- (void)invalidate;
- (void)stop;
@end
