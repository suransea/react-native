/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include <react/cxxstableapi/PrivateGuard.h>

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface RCTSkiaMetalRenderer : NSObject
+ (nullable instancetype)renderer;
- (void)beginFrame;
- (void)endBatch;
- (void)addTag:(int)tag
      revision:(int)revision
         owner:(UIView *)owner
             z:(NSInteger)z
     transform:(CGAffineTransform)transform
          clip:(CGRect)clip
         paths:(NSArray<UIBezierPath *> *)paths
       opacity:(CGFloat)opacity;
- (BOOL)presentSurface:(int)surface
                  root:(UIView *)root
                 scale:(CGFloat)scale
             presented:(void (^_Nullable)(CFTimeInterval time))presented;
- (void)removeLayers;
@end

NS_ASSUME_NONNULL_END
