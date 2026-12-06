/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <react/cxxstableapi/PrivateGuard.h>

#include <jni.h>

namespace facebook::react::skia {
struct GpuRaster;
GpuRaster *createGpuRaster();
void releaseGpuRaster(GpuRaster *raster);
bool drawHardwareBuffer(
    GpuRaster *raster,
    JNIEnv *env,
    jobject buffer,
    int surface,
    int tag,
    int revision,
    int width,
    int height,
    float scale,
    int left,
    int top);
} // namespace facebook::react::skia
