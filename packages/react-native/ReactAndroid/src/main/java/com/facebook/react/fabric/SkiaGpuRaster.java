/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric;

import android.graphics.Bitmap;
import android.graphics.ColorSpace;
import android.graphics.Rect;
import android.hardware.HardwareBuffer;
import androidx.annotation.Nullable;
import androidx.annotation.RequiresApi;
import com.facebook.react.common.annotations.FrameworkAPI;

/** UI-thread Ganesh context shared by the Fabric surface and its embedded view hosts. */
@RequiresApi(29)
@FrameworkAPI
public final class SkiaGpuRaster implements AutoCloseable {
  private long context;
  private boolean attempted;

  @Nullable
  Bitmap draw(int surface, int tag, int revision, float density, Rect bounds) {
    if (!attempted) {
      attempted = true;
      context = SkiaRaster.createGpu();
    }
    if (context == 0) {
      return null;
    }
    int width = bounds.width();
    int height = bounds.height();
    long usage = HardwareBuffer.USAGE_GPU_COLOR_OUTPUT | HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE;
    if (!HardwareBuffer.isSupported(width, height, HardwareBuffer.RGBA_8888, 1, usage)) {
      return null;
    }
    try (HardwareBuffer buffer =
        HardwareBuffer.create(width, height, HardwareBuffer.RGBA_8888, 1, usage)) {
      if (SkiaRaster.gpuNode(
          context,
          buffer,
          surface,
          tag,
          revision,
          width,
          height,
          density,
          bounds.left,
          bounds.top)) {
        return Bitmap.wrapHardwareBuffer(buffer, ColorSpace.get(ColorSpace.Named.SRGB));
      }
    } catch (IllegalArgumentException
        | IllegalStateException
        | UnsupportedOperationException ignored) {
      // Allocation or import may fail for this tile. The caller can still paint it in software.
    }
    return null;
  }

  @Override
  public void close() {
    attempted = true;
    if (context != 0) {
      SkiaRaster.releaseGpu(context);
      context = 0;
    }
  }
}
