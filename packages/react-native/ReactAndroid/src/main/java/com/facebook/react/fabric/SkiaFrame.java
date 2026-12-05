/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.util.LruCache;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import com.facebook.react.ReactRootView;
import com.facebook.react.bridge.ReadableMap;
import com.facebook.react.uimanager.TransformHelper;
import java.util.WeakHashMap;

/** Composes Skia content and embedded views in Fabric paint order. */
public final class SkiaFrame {
  private static final int HEADER = 23;
  private final ViewGroup root;
  private final int host;
  private boolean ownsGesture;
  private boolean recognizerOwnsGesture;
  private SkiaGestureTarget.Receiver receiver;
  private java.util.List<SkiaGestureTarget> gesturePath;

  private void findGestureReceiver(MotionEvent event) {
    receiver = null;
    gesturePath = null;
    int[] records = SkiaRaster.gesturePath(
        surface, host, event.getX() / density, event.getY() / density, density);
    java.util.ArrayList<SkiaGestureTarget> path = new java.util.ArrayList<>();
    for (int i = 0; i < records.length; i += 12) {
      SkiaGestureTarget target = new SkiaGestureTarget(records, i);
      path.add(target);
      View view = root.findViewById(target.tag);
      if (view instanceof SkiaGestureTarget.Receiver) {
        gesturePath = path;
        receiver = (SkiaGestureTarget.Receiver) view;
        break;
      }
    }
  }

  private void cancelRecognizer(MotionEvent event) {
    if (receiver == null)
      return;
    MotionEvent cancel = MotionEvent.obtain(event);
    cancel.setAction(MotionEvent.ACTION_CANCEL);
    try {
      receiver.onSkiaTouch(cancel, gesturePath);
    } finally {
      cancel.recycle();
      receiver = null;
      gesturePath = null;
    }
  }
  private static final WeakHashMap<View, Integer> portals = new WeakHashMap<>();
  private final int surface;
  private final float density;
  private final Matrix matrix = new Matrix();
  private final float[] values = new float[9];
  private final Rect clip = new Rect();
  private final RectF destination = new RectF();
  private final Path path = new Path();
  private final float[] radii = new float[8];
  private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
  private static final class Tile {
    final Rect bounds;
    final int revision;
    final Bitmap pixels;
    Tile(Rect bounds, int revision) {
      this.bounds = new Rect(bounds);
      this.revision = revision;
      pixels = Bitmap.createBitmap(bounds.width(), bounds.height(), Bitmap.Config.ARGB_8888);
    }
  }
  private final LruCache<Integer, Tile> tiles = new LruCache<Integer, Tile>(16 * 1024 * 1024) {
    @Override
    protected int sizeOf(Integer key, Tile tile) {
      return tile.pixels.getAllocationByteCount();
    }
  };

  public SkiaFrame(ViewGroup root, int surface, int host) {
    this.root = root;
    this.surface = surface;
    this.host = host;
    if (host != surface)
      synchronized (portals) {
        portals.put(root, surface);
      }
    this.density = root.getResources().getDisplayMetrics().density;
  }

  private SkiaAccessibility accessibility;

  public boolean providesAccessibilityNodes() {
    return accessibility == null || !accessibility.initializingHost;
  }

  public android.view.accessibility.AccessibilityNodeProvider accessibilityProvider() {
    if (accessibility == null)
      accessibility = new SkiaAccessibility(root, surface, host);
    return accessibility;
  }

  public boolean hover(MotionEvent event) {
    if (accessibility == null) {
      android.view.accessibility.AccessibilityManager manager =
          (android.view.accessibility.AccessibilityManager) root.getContext().getSystemService(
              android.content.Context.ACCESSIBILITY_SERVICE);
      if (!manager.isTouchExplorationEnabled())
        return false;
    }
    accessibilityProvider();
    return accessibility.hover(event);
  }

  public void removePortal() {
    if (accessibility != null) {
      accessibility.release();
      accessibility = null;
    }
    synchronized (portals) {
      portals.remove(root);
    }
  }

  static void invalidatePortals(int surface) {
    synchronized (portals) {
      for (java.util.Map.Entry<View, Integer> entry : portals.entrySet()) {
        View view = entry.getKey();
        if (view != null && entry.getValue() == surface)
          view.postInvalidateOnAnimation();
      }
    }
  }

  private int primaryPointerId = MotionEvent.INVALID_POINTER_ID;

  public boolean touch(MotionEvent event) {
    int action = event.getActionMasked();
    if (action != MotionEvent.ACTION_DOWN && !ownsGesture)
      return false;
    int phase;
    switch (action) {
      case MotionEvent.ACTION_DOWN:
        primaryPointerId = event.getPointerId(0);
        phase = 0;
        break;
      case MotionEvent.ACTION_POINTER_DOWN:
      case MotionEvent.ACTION_POINTER_UP:
        if (receiver != null && receiver.onSkiaTouch(event, gesturePath)
            && !recognizerOwnsGesture) {
          recognizerOwnsGesture = true;
          cancelRasterTouch(event);
        }
        if (action == MotionEvent.ACTION_POINTER_UP
            && event.getPointerId(event.getActionIndex()) == primaryPointerId) {
          if (!recognizerOwnsGesture)
            cancelRasterTouch(event);
          primaryPointerId = MotionEvent.INVALID_POINTER_ID;
        }
        return ownsGesture;
      case MotionEvent.ACTION_MOVE:
        phase = 1;
        break;
      case MotionEvent.ACTION_UP:
        phase = 2;
        break;
      case MotionEvent.ACTION_CANCEL:
        phase = 3;
        break;
      default:
        return ownsGesture;
    }
    if (phase == 0) {
      recognizerOwnsGesture = false;
      receiver = null;
      gesturePath = null;
    }
    // Let a tap recognizer finish before releasing the same press to JS.
    if (phase == 2 && receiver != null && receiver.onSkiaTouch(event, gesturePath)) {
      phase = 3;
    }
    int result = SkiaRaster.IGNORED;
    if (!recognizerOwnsGesture && primaryPointerId != MotionEvent.INVALID_POINTER_ID) {
      result =
          SkiaRaster.touch(surface, host, phase, event.getX() / density, event.getY() / density,
              event.getRawX() / density, event.getRawY() / density, event.getEventTime());
    }
    if (phase == 0) {
      ownsGesture = result != SkiaRaster.IGNORED;
      if (ownsGesture)
        findGestureReceiver(event);
    }
    if (phase == 3 || result == SkiaRaster.SCROLLED) {
      cancelRecognizer(event);
    } else if (phase < 2 && receiver != null && receiver.onSkiaTouch(event, gesturePath)
        && !recognizerOwnsGesture) {
      recognizerOwnsGesture = true;
      SkiaRaster.touch(surface, host, 3, event.getX() / density, event.getY() / density,
          event.getRawX() / density, event.getRawY() / density, event.getEventTime());
    }
    boolean handled = ownsGesture;
    if (phase >= 2) {
      receiver = null;
      gesturePath = null;
      ownsGesture = false;
      recognizerOwnsGesture = false;
    }
    return handled;
  }

  private void cancelRasterTouch(MotionEvent event) {
    SkiaRaster.touch(surface, host, 3, event.getX() / density, event.getY() / density,
        event.getRawX() / density, event.getRawY() / density, event.getEventTime());
  }

  public static boolean updateAnimated(int tag, ReadableMap props) {
    float alpha = Float.NaN;
    float[] transform = null;
    if (props.hasKey("opacity"))
      alpha = props.isNull("opacity") ? 1 : (float) props.getDouble("opacity");
    if (props.hasKey("transform")) {
      double[] result = new double[16];
      if (!props.isNull("transform"))
        TransformHelper.processTransform(props.getArray("transform"), result);
      else
        result[0] = result[5] = result[10] = result[15] = 1;
      transform = new float[16];
      for (int i = 0; i < 16; ++i) transform[i] = (float) result[i];
    }
    return (!Float.isNaN(alpha) || transform != null) && SkiaRaster.animated(tag, alpha, transform);
  }

  private final Rect mEmbeddedClip = new Rect();

  public boolean drawSurface(Canvas canvas) {
    int[] entries = com.facebook.react.fabric.SkiaRaster.geometry(surface, density);
    for (int offset = 0; offset < entries.length;) {
      int i = offset;
      int shapeCount = entries[i + 7];
      offset += 8 + shapeCount * 8;
      View view = root.findViewById(entries[i]);
      if (view == null)
        continue;
      SkiaEmbeddedClip.update(view, entries, i + 8, shapeCount);
      view.offsetLeftAndRight(entries[i + 1] - view.getLeft());
      view.offsetTopAndBottom(entries[i + 2] - view.getTop());
      if (entries[i + 3] < 0) {
        if (view.getClipBounds(mEmbeddedClip))
          view.setClipBounds(null);
      } else {
        mEmbeddedClip.set(entries[i + 3], entries[i + 4], entries[i + 5], entries[i + 6]);
        view.setClipBounds(mEmbeddedClip);
      }
    }
    return draw(canvas);
  }

  public boolean draw(Canvas canvas) {
    if (accessibility != null)
      accessibility.sceneChanged();
    int[] entries = SkiaRaster.frame(surface, host);
    if (entries.length == 0)
      return false;
    int save = canvas.save();
    try {
      canvas.scale(density, density);
      for (int i = 1; i < entries.length; i = entries[i]) drawBranch(canvas, entries, i);
    } finally {
      canvas.restoreToCount(save);
    }
    if (entries[0] != 0)
      root.postInvalidateOnAnimation();
    return true;
  }

  private static float number(int[] e, int i) {
    return Float.intBitsToFloat(e[i]);
  }

  private void drawBranch(Canvas c, int[] e, int i) {
    int save = c.save();
    try {
      for (int j = 0; j < 9; j++) values[j] = number(e, i + 14 + j);
      matrix.setValues(values);
      c.concat(matrix);
      float w = number(e, i + 5), h = number(e, i + 6);
      if (e[i + 4] != 0) {
        if (!c.clipRect(0, 0, w, h))
          return;
        for (int j = 0; j < 4; j++) radii[2 * j] = radii[2 * j + 1] = number(e, i + 10 + j);
        if (radii[0] > 0 || radii[2] > 0 || radii[4] > 0 || radii[6] > 0) {
          path.rewind();
          path.addRoundRect(0, 0, w, h, radii, Path.Direction.CW);
          if (!c.clipPath(path))
            return;
        }
      }
      float alpha = number(e, i + 7);
      if (alpha < 1)
        c.saveLayerAlpha(null, Math.round(255 * alpha));
      int tag = e[i + 1];
      if (e[i + 2] == 2) {
        if (!c.quickReject(0, 0, w, h, Canvas.EdgeType.AA)) {
          View view = root.findViewById(tag);
          if (view != null && view.getVisibility() == View.VISIBLE) {
            c.scale(1 / density, 1 / density);
            view.draw(c);
          }
        }
        return;
      }
      if (e[i + 2] == 3 && !c.quickReject(0, 0, w, h, Canvas.EdgeType.AA)) {
        fill.setColor(e[i + 3]);
        float tl = number(e, i + 10), tr = number(e, i + 11);
        float br = number(e, i + 12), bl = number(e, i + 13);
        if (tl == tr && tl == br && tl == bl) {
          if (tl == 0)
            c.drawRect(0, 0, w, h, fill);
          else
            c.drawRoundRect(0, 0, w, h, tl, tl, fill);
        } else {
          radii[0] = radii[1] = tl;
          radii[2] = radii[3] = tr;
          radii[4] = radii[5] = br;
          radii[6] = radii[7] = bl;
          path.rewind();
          path.addRoundRect(0, 0, w, h, radii, Path.Direction.CW);
          c.drawPath(path, fill);
        }
      }
      if (e[i + 2] == 1)
        drawTile(c, tag, e[i + 3], w, h);
      c.translate(-number(e, i + 8), -number(e, i + 9));
      for (int child = i + HEADER; child < e[i]; child = e[child]) drawBranch(c, e, child);
    } finally {
      c.restoreToCount(save);
    }
  }

  private void drawTile(Canvas c, int tag, int revision, float w, float h) {
    if (!c.getClipBounds(clip) || !clip.intersect(0, 0, (int) Math.ceil(w), (int) Math.ceil(h)))
      return;
    clip.set((int) Math.floor(clip.left * density), (int) Math.floor(clip.top * density),
        (int) Math.ceil(Math.min(w, clip.right) * density),
        (int) Math.ceil(Math.min(h, clip.bottom) * density));
    if (clip.isEmpty())
      return;
    Tile tile = tiles.get(tag);
    if (tile == null || tile.revision != revision || !tile.bounds.contains(clip)) {
      // Cache complete small text and image tiles so scrolling a row into view
      // does not allocate and rasterize a taller bitmap on every frame.
      int width = (int) Math.ceil(w * density), height = (int) Math.ceil(h * density);
      if (width > 0 && height > 0 && (long) width * height <= 65536) {
        clip.set(0, 0, width, height);
      }
      tile = new Tile(clip, revision);
      if (!SkiaRaster.rasterNode(surface, tag, revision, tile.pixels, density, clip.left, clip.top))
        return;
      tiles.put(tag, tile);
    }
    destination.set(tile.bounds.left / density, tile.bounds.top / density,
        tile.bounds.right / density, tile.bounds.bottom / density);
    c.drawBitmap(tile.pixels, null, destination, paint);
  }
}
