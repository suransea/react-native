/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include <react/cxxstableapi/PrivateGuard.h>

#import <UIKit/UIKit.h>
#import <simd/simd.h>

NS_ASSUME_NONNULL_BEGIN

// Keeps UIKit's model-layer coordinates at touch-down while displaying the
// current scene geometry. Discard the capture when UIKit finishes tracking.
@interface RCTSkiaNativeTouchGeometry : NSObject
- (instancetype)initWithView:(UIView *)view localToRoot:(simd_double3x3)localToRoot;
@property (nonatomic, weak, readonly, nullable) UIView *view;
- (void)applyInRoot:(UIView *)root;
- (void)restore;
@end

NS_ASSUME_NONNULL_END
