/**
 * This source code is licensed under the MIT license found in the LICENSE file in the root
 * directory of this source tree.
 */
package com.facebook.react.fabric;

import android.content.Context;
import android.graphics.Bitmap;
import androidx.annotation.Nullable;
import com.facebook.common.executors.CallerThreadExecutor;
import com.facebook.common.references.CloseableReference;
import com.facebook.datasource.DataSource;
import com.facebook.drawee.backends.pipeline.Fresco;
import com.facebook.imagepipeline.datasource.BaseBitmapDataSubscriber;
import com.facebook.imagepipeline.image.CloseableImage;
import com.facebook.imagepipeline.request.ImageRequest;
import com.facebook.jni.HybridData;
import com.facebook.proguard.annotations.DoNotStrip;
import com.facebook.react.common.annotations.FrameworkAPI;
import com.facebook.react.views.imagehelper.ImageSource;

/** JNI interface shared by the Fabric mounting manager and the root bitmap host. */
@DoNotStrip
@FrameworkAPI
public final class SkiaRaster {
  private final Context context;
  private final Runnable invalidateRoot;

  SkiaRaster(Context context, Runnable invalidateRoot) {
    this.context = context.getApplicationContext();
    this.invalidateRoot = invalidateRoot;
    SkiaFonts.initialize(this.context);
  }

  static native boolean isAvailable();

  static native long createGpu();

  static native void releaseGpu(long raster);

  static native boolean gpuNode(
      long raster,
      Object buffer,
      int surface,
      int tag,
      int revision,
      int width,
      int height,
      float scale,
      int left,
      int top);

  public native void attach(int surfaceId);

  private static native void complete(
      int surfaceId, int tag, long request, @Nullable Bitmap bitmap);

  @DoNotStrip
  private void invalidate(int surface) {
    SkiaFrame.invalidatePortals(surface);
    invalidateRoot.run();
  }

  @DoNotStrip
  private Runnable load(int surfaceId, int tag, long request, String uri) {
    try {
      ImageSource source = new ImageSource(context, uri);
      DataSource<CloseableReference<CloseableImage>> data =
          Fresco.getImagePipeline().fetchDecodedImage(ImageRequest.fromUri(source.getUri()), this);
      data.subscribe(
          new BaseBitmapDataSubscriber() {
            @Override
            protected void onNewResultImpl(@Nullable Bitmap bitmap) {
              Bitmap copy = null;
              try {
                if (bitmap != null && bitmap.getConfig() != Bitmap.Config.ARGB_8888) {
                  copy = bitmap.copy(Bitmap.Config.ARGB_8888, false);
                }
                complete(surfaceId, tag, request, copy != null ? copy : bitmap);
              } finally {
                if (copy != null) copy.recycle();
              }
            }

            @Override
            protected void onFailureImpl(DataSource<CloseableReference<CloseableImage>> source) {
              complete(surfaceId, tag, request, null);
            }
          },
          CallerThreadExecutor.getInstance());
      return data::close;
    } catch (RuntimeException error) {
      complete(surfaceId, tag, request, null);
      return () -> {};
    }
  }

  public static native int[] geometry(int id, float density);

  static native void semantics(int surface, int host, SkiaAccessibility collector);

  static native boolean semanticAction(int surface, int tag, int action);

  @DoNotStrip
  static final class HitFrame {
    @DoNotStrip private final HybridData mHybridData;

    @DoNotStrip
    private HitFrame(HybridData data) {
      mHybridData = data;
    }
  }

  static native int[] frame(int surface, int host, float density, HitFrame[] recorded);

  public static native boolean portal(int surface, int tag, boolean redirected);

  static native boolean rasterNode(
      int surface, int tag, int revision, Bitmap bitmap, float scale, int left, int top);

  public static native boolean hasVirtualNode(int surface, int tag);

  static native boolean animated(int surface, int tag, float alpha, @Nullable float[] matrix);

  // Values from skia::TouchResult.
  public static final int IGNORED = 0;
  public static final int SCROLLED = 2;
  static final int EMBEDDED_SCROLL_CANDIDATE = 3;

  static native int[] gesturePath(
      int surface, int host, float x, float y, float density, @Nullable HitFrame frame);

  static native int[] embeddedTouchTarget(
      int surface, int host, float x, float y, float density, HitFrame frame);

  static native boolean sameTouchTarget(
      int surface, int host, float x, float y, float density, HitFrame first, HitFrame second);

  static native int touchInFrame(
      int surfaceId,
      int host,
      int phase,
      float x,
      float y,
      float screenX,
      float screenY,
      double time,
      @Nullable HitFrame frame);

  public static int touch(
      int surfaceId,
      int host,
      int phase,
      float x,
      float y,
      float screenX,
      float screenY,
      double time) {
    return touchInFrame(surfaceId, host, phase, x, y, screenX, screenY, time, null);
  }
}
