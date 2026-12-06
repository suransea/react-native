/**
 * This source code is licensed under the MIT license found in the LICENSE file in the root
 * directory of this source tree.
 */
package com.facebook.react.fabric;

import android.graphics.Canvas;
import android.graphics.Outline;
import android.graphics.Path;
import android.os.Build;
import android.view.View;
import android.view.ViewOutlineProvider;
import com.facebook.react.R;
import com.facebook.react.ReactRootView;
import com.facebook.react.common.annotations.FrameworkAPI;
import com.facebook.react.views.view.ReactViewGroup;
import java.util.Arrays;

/** Clips embedded views to the rounded bounds of their flattened ancestors. */
@FrameworkAPI
public final class SkiaEmbeddedClip extends ViewOutlineProvider {
  private final int[] shapes;
  private final Path mask = new Path();
  private final ViewOutlineProvider previousOutline;
  private final boolean previousClip;
  private final boolean useOutline;

  private SkiaEmbeddedClip(View view, int[] entries, int offset, int count) {
    shapes = Arrays.copyOfRange(entries, offset, offset + count * 8);
    previousOutline = view.getOutlineProvider();
    previousClip = view.getClipToOutline();
    useOutline =
        !(view.getParent() instanceof ReactViewGroup || view.getParent() instanceof ReactRootView);
    float[] radii = new float[8];
    for (int i = 0; i < shapes.length; i += 8) {
      for (int j = 0; j < 4; j++) {
        radii[j * 2] = radii[j * 2 + 1] = shapes[i + 4 + j];
      }
      Path path = new Path();
      path.addRoundRect(
          shapes[i], shapes[i + 1], shapes[i + 2], shapes[i + 3], radii, Path.Direction.CW);
      if (i == 0) mask.set(path);
      else mask.op(path, Path.Op.INTERSECT);
    }
  }

  public static void update(View view, int[] entries, int offset, int count) {
    SkiaEmbeddedClip old = (SkiaEmbeddedClip) view.getTag(R.id.skia_embedded_clip);
    if (old == null && count == 0) return;
    if (old != null) {
      boolean customParent =
          !(view.getParent() instanceof ReactViewGroup
              || view.getParent() instanceof ReactRootView);
      if (old.useOutline == customParent && old.matches(entries, offset, count)) return;
      if (old.useOutline && view.getOutlineProvider() == old) {
        view.setOutlineProvider(old.previousOutline);
        view.setClipToOutline(old.previousClip);
      }
    }
    SkiaEmbeddedClip next = count == 0 ? null : new SkiaEmbeddedClip(view, entries, offset, count);
    view.setTag(R.id.skia_embedded_clip, next);
    if (next != null && next.useOutline) {
      view.setOutlineProvider(next);
      view.setClipToOutline(true);
    }
    view.invalidate();
  }

  private boolean matches(int[] entries, int offset, int count) {
    if (shapes.length != count * 8) return false;
    for (int i = 0; i < shapes.length; i++) {
      if (shapes[i] != entries[offset + i]) return false;
    }
    return true;
  }

  /** Clip in the parent canvas to preserve the child view’s own outline. */
  public static int apply(Canvas canvas, View child) {
    SkiaEmbeddedClip clip = (SkiaEmbeddedClip) child.getTag(R.id.skia_embedded_clip);
    if (clip == null || clip.useOutline) return 0;
    int save = canvas.save();
    canvas.translate(child.getLeft(), child.getTop());
    canvas.clipPath(clip.mask);
    canvas.translate(-child.getLeft(), -child.getTop());
    return save;
  }

  @Override
  public void getOutline(View view, Outline outline) {
    if (shapes.length == 8
        && shapes[4] == shapes[5]
        && shapes[4] == shapes[6]
        && shapes[4] == shapes[7]) {
      outline.setRoundRect(shapes[0], shapes[1], shapes[2], shapes[3], shapes[4]);
    } else if (Build.VERSION.SDK_INT >= 30) {
      outline.setPath(mask);
    } else if (!mask.isEmpty() && mask.isConvex()) {
      outline.setConvexPath(mask);
    }
  }
}
