/**
 * This source code is licensed under the MIT license found in the LICENSE file in the root
 * directory of this source tree.
 */
package com.facebook.react.fabric;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.Build;
import android.os.Trace;
import android.util.LruCache;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewParent;
import android.view.accessibility.AccessibilityManager;
import android.view.accessibility.AccessibilityNodeProvider;
import com.facebook.react.bridge.ReadableMap;
import com.facebook.react.common.annotations.FrameworkAPI;
import com.facebook.react.fabric.mounting.SurfaceMountingManager;
import com.facebook.react.uimanager.TouchTargetHelper;
import com.facebook.react.uimanager.TransformHelper;
import com.facebook.react.views.view.ReactViewGroup;
import java.util.WeakHashMap;

/** Composes Skia content and embedded views in Fabric paint order. */
@FrameworkAPI
public final class SkiaFrame {
  private static final int ELEVATED_OUTLINE = 8;
  private ShadowCache shadows;

  // RenderNode records an outline without adding a View to the hierarchy. Android
  // projects its ambient and spot shadows with the window's actual light source.
  @android.annotation.TargetApi(29)
  private static final class ShadowCache {
    final LruCache<Integer, android.graphics.RenderNode> nodes = new LruCache<>(128);
    final android.graphics.Outline outline = new android.graphics.Outline();
    final Path path = new Path();
    final float[] corners = new float[8];

    void draw(Canvas canvas, int[] entries, int i, float density, float alpha) {
      int width = Math.round(number(entries, i + 5) * density);
      int height = Math.round(number(entries, i + 6) * density);
      if (width <= 0 || height <= 0) return;
      int tag = entries[i + 1];
      android.graphics.RenderNode node = nodes.get(tag);
      if (node == null) {
        node = new android.graphics.RenderNode("Fabric shadow");
        nodes.put(tag, node);
      }
      node.setPosition(0, 0, width, height);
      if (!node.hasDisplayList()) {
        node.beginRecording();
        node.endRecording();
      }
      for (int j = 0; j < 4; j++) {
        corners[2 * j] = corners[2 * j + 1] = number(entries, i + 10 + j) * density;
      }
      if (corners[0] == corners[2] && corners[0] == corners[4] && corners[0] == corners[6]) {
        outline.setRoundRect(0, 0, width, height, corners[0]);
      } else {
        path.rewind();
        path.addRoundRect(0, 0, width, height, corners, Path.Direction.CW);
        outline.setConvexPath(path);
      }
      outline.setAlpha(alpha);
      node.setOutline(outline);
      node.setElevation(number(entries, i + HEADER) * density);
      int color = entries[i + HEADER + 1];
      node.setAmbientShadowColor(color);
      node.setSpotShadowColor(color);
      int save = canvas.save();
      canvas.scale(1 / density, 1 / density);
      canvas.enableZ();
      canvas.drawRenderNode(node);
      canvas.disableZ();
      canvas.restoreToCount(save);
    }
  }

  private static final int HEADER = 23;

  @FrameworkAPI
  public interface ChildDrawer {
    void drawSkiaChild(Canvas canvas, View child, long drawingTime);
  }

  private final ChildDrawer childDrawer;
  private final ViewGroup root;
  private final int host;
  private final SurfaceMountingManager mountingManager;
  private final SkiaRaster.HitFrame[] recording = new SkiaRaster.HitFrame[1];
  private SkiaRaster.HitFrame drawnFrame;
  private final SkiaFrameTimeline timeline;
  private final java.util.ArrayDeque<MotionEvent> pending = new java.util.ArrayDeque<>();
  private SkiaRaster.HitFrame pendingDownFrame;
  private final Runnable inputTimeout = () -> drainPending(true);
  private boolean ownsGesture;
  private boolean recognizerOwnsGesture;
  private SkiaGestureTarget.Receiver receiver;
  private java.util.List<SkiaGestureTarget> gesturePath;

  private void findGestureReceiver(MotionEvent event, SkiaRaster.HitFrame frame) {
    receiver = null;
    gesturePath = null;
    int[] records =
        SkiaRaster.gesturePath(
            surface, host, event.getX() / density, event.getY() / density, density, frame);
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
    if (receiver == null) return;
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
    final boolean hardware;

    Tile(Rect bounds, int revision, Bitmap pixels, boolean hardware) {
      this.bounds = new Rect(bounds);
      this.revision = revision;
      this.pixels = pixels;
      this.hardware = hardware;
    }
  }

  private final LruCache<Integer, Tile> tiles =
      new LruCache<Integer, Tile>(16 * 1024 * 1024) {
        @Override
        protected int sizeOf(Integer key, Tile tile) {
          return tile.hardware
              ? (int)
                  Math.min(Integer.MAX_VALUE, (long) tile.bounds.width() * tile.bounds.height() * 4)
              : tile.pixels.getAllocationByteCount();
        }
      };

  public SkiaFrame(ViewGroup root, int surface, int host, SurfaceMountingManager mountingManager) {
    this(root, surface, host, mountingManager, null);
  }

  public SkiaFrame(
      ViewGroup root,
      int surface,
      int host,
      SurfaceMountingManager mountingManager,
      ChildDrawer childDrawer) {
    this.childDrawer = childDrawer;
    this.mountingManager = mountingManager;
    this.root = root;
    this.surface = surface;
    timeline =
        Build.VERSION.SDK_INT >= 35
            ? new SkiaFrameTimeline(root, () -> drainPending(false), this::discardPending)
            : null;
    this.host = host;
    if (host != surface)
      synchronized (portals) {
        portals.put(root, surface);
      }
    this.density = root.getResources().getDisplayMetrics().density;
  }

  private SkiaAccessibility accessibility;

  public boolean belongsTo(SurfaceMountingManager manager) {
    return mountingManager == manager;
  }

  public boolean providesAccessibilityNodes() {
    return accessibility == null || !accessibility.initializingHost;
  }

  public android.view.accessibility.AccessibilityNodeProvider accessibilityProvider() {
    if (accessibility == null) accessibility = new SkiaAccessibility(root, surface, host);
    return accessibility;
  }

  public boolean hover(MotionEvent event) {
    if (accessibility == null) {
      android.view.accessibility.AccessibilityManager manager =
          (android.view.accessibility.AccessibilityManager)
              root.getContext().getSystemService(android.content.Context.ACCESSIBILITY_SERVICE);
      if (!manager.isTouchExplorationEnabled()) return false;
    }
    accessibilityProvider();
    return accessibility.hover(event);
  }

  private void discardPending() {
    cancelCapture();
    root.removeCallbacks(inputTimeout);
    while (!pending.isEmpty()) pending.removeFirst().recycle();
    pendingDownFrame = null;
  }

  public void removePortal() {
    if (timeline != null) timeline.dispose();
    drawnFrame = null;
    recording[0] = null;
    if (accessibility != null) {
      accessibility.release();
      accessibility = null;
    }
    synchronized (portals) {
      portals.remove(root);
    }
  }

  public static void sendAccessibilityEvent(View root, int surface, int tag, int type) {
    if (root == null || !root.isAttachedToWindow()) return;
    AccessibilityManager manager =
        (AccessibilityManager) root.getContext().getSystemService(Context.ACCESSIBILITY_SERVICE);
    if (!manager.isEnabled()) return;
    if (sendVirtualEvent(root, tag, type)) return;
    // A native pager or modal can own the provider for its visible virtual descendants.
    synchronized (portals) {
      for (java.util.Map.Entry<View, Integer> entry : portals.entrySet()) {
        View host = entry.getKey();
        if (entry.getValue() == surface
            && host != null
            && host.isShown()
            && sendVirtualEvent(host, tag, type)) return;
      }
    }
  }

  private static boolean sendVirtualEvent(View host, int tag, int type) {
    AccessibilityNodeProvider provider = host.getAccessibilityNodeProvider();
    return provider instanceof SkiaAccessibility
        && ((SkiaAccessibility) provider).sendEventForTag(tag, type);
  }

  static void invalidatePortals(int surface) {
    synchronized (portals) {
      for (java.util.Map.Entry<View, Integer> entry : portals.entrySet()) {
        View view = entry.getKey();
        if (view != null && entry.getValue() == surface) view.postInvalidateOnAnimation();
      }
    }
  }

  private int primaryPointerId = MotionEvent.INVALID_POINTER_ID;

  @FrameworkAPI
  public interface NativeTouchDispatcher {
    boolean dispatch(MotionEvent event);
  }

  private View capturedView;
  private SkiaGestureTarget capturedTarget;
  private MotionEvent lastCapturedEvent;
  private boolean captureEnded;
  private final View.OnAttachStateChangeListener captureAttachment =
      new View.OnAttachStateChangeListener() {
        @Override
        public void onViewAttachedToWindow(View view) {}

        @Override
        public void onViewDetachedFromWindow(View view) {
          if (capturedView == view) {
            captureEnded = true;
            cancelCapture();
          }
        }
      };

  private void finishCapture() {
    if (capturedView != null) capturedView.removeOnAttachStateChangeListener(captureAttachment);
    capturedView = null;
    capturedTarget = null;
    if (lastCapturedEvent != null) lastCapturedEvent.recycle();
    lastCapturedEvent = null;
  }

  private void cancelCapture() {
    if (capturedView != null && lastCapturedEvent != null) {
      View view = capturedView;
      MotionEvent cancel = MotionEvent.obtain(lastCapturedEvent);
      finishCapture();
      try {
        cancel.setAction(MotionEvent.ACTION_CANCEL);
        view.dispatchTouchEvent(cancel);
      } finally {
        cancel.recycle();
      }
    }
    finishCapture();
  }

  private boolean dispatchCaptured(MotionEvent event) {
    if (captureEnded) return true;
    if (capturedView == null || findEmbeddedView(capturedTarget.tag) != capturedView) {
      cancelCapture();
      captureEnded = true;
      return true;
    }
    MotionEvent local = MotionEvent.obtain(event);
    try {
      local.transform(capturedTarget.hostToLocal);
      if (lastCapturedEvent != null) lastCapturedEvent.recycle();
      lastCapturedEvent = MotionEvent.obtain(local);
      capturedView.dispatchTouchEvent(local);
    } finally {
      local.recycle();
      if (event.getActionMasked() == MotionEvent.ACTION_UP
          || event.getActionMasked() == MotionEvent.ACTION_CANCEL) {
        finishCapture();
        captureEnded = true;
      }
    }
    return true;
  }

  private boolean observingEmbedded;
  private boolean embeddedDisallowsIntercept;

  public void disallowEmbeddedIntercept(boolean disallow) {
    embeddedDisallowsIntercept = disallow;
  }

  // A modal dispatches into the portal before the window's JS touch dispatcher.
  // Only native fallback re-enters the same portal through Android's normal view tree.
  private boolean forwardingModalTouch;

  @FrameworkAPI
  public static final class ModalTouchDispatcher {
    private SkiaFrame active;

    private static SkiaFrame portal(View child) {
      if (!(child instanceof ReactViewGroup)) return null;
      return ((ReactViewGroup) child).getSkiaPortalFrame();
    }

    private static SkiaFrame target(ViewGroup dialog, MotionEvent event) {
      if (dialog.getChildCount() == 1) {
        View child = dialog.getChildAt(0);
        return child.getVisibility() == View.VISIBLE ? portal(child) : null;
      }
      for (int i = 0; i < dialog.getChildCount(); i++) {
        if (portal(dialog.getChildAt(i)) == null) continue;
        int[] nativeTag = new int[1];
        TouchTargetHelper.findTargetTagForTouch(event.getX(), event.getY(), dialog, nativeTag);
        View hit = dialog.findViewById(nativeTag[0]);
        while (hit != null && hit != dialog && hit.getParent() instanceof View) {
          if (hit.getParent() == dialog) return portal(hit);
          hit = (View) hit.getParent();
        }
        break;
      }
      return null;
    }

    public boolean dispatch(
        ViewGroup dialog, MotionEvent event, NativeTouchDispatcher nativeTouch) {
      int action = event.getActionMasked();
      if (action == MotionEvent.ACTION_DOWN) active = target(dialog, event);
      SkiaFrame frame = active;
      if (frame == null) return nativeTouch.dispatch(event);
      MotionEvent local = event;
      try {
        View child = frame.root;
        if (child.getParent() != dialog || portal(child) != frame) return true;
        int dx = dialog.getScrollX() - child.getLeft();
        int dy = dialog.getScrollY() - child.getTop();
        if (dx != 0 || dy != 0 || !child.getMatrix().isIdentity()) {
          local = MotionEvent.obtain(event);
          local.offsetLocation(dx, dy);
          if (!child.getMatrix().isIdentity()) {
            Matrix inverse = new Matrix();
            if (!child.getMatrix().invert(inverse)) return true;
            local.transform(inverse);
          }
        }
        if (action == MotionEvent.ACTION_DOWN
            && (local.getX() < 0
                || local.getY() < 0
                || local.getX() >= child.getWidth()
                || local.getY() >= child.getHeight())) {
          active = null;
          return nativeTouch.dispatch(event);
        }
        return frame.dispatchTouch(
            local,
            forwarded -> {
              // Android dispatch needs dialog coordinates, including when a scroll
              // takes the gesture and the portal sends a cancellation to the child.
              MotionEvent dialogEvent = event;
              if (forwarded.getAction() != event.getAction()) {
                dialogEvent = MotionEvent.obtain(event);
                dialogEvent.setAction(forwarded.getAction());
              }
              frame.forwardingModalTouch = true;
              try {
                return nativeTouch.dispatch(dialogEvent);
              } finally {
                frame.forwardingModalTouch = false;
                if (dialogEvent != event) dialogEvent.recycle();
              }
            });
      } finally {
        if (local != event) local.recycle();
        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) active = null;
      }
    }
  }

  public boolean dispatchTouch(MotionEvent event, NativeTouchDispatcher nativeTouch) {
    if (forwardingModalTouch) return nativeTouch.dispatch(event);
    if (timeline != null && drawnFrame != null) {
      if (!pending.isEmpty()
          && (pending.size() >= 16 || event.getActionMasked() == MotionEvent.ACTION_DOWN)) {
        drainPending(true);
      }
      if (!pending.isEmpty()) {
        pending.addLast(MotionEvent.obtain(event));
        return true;
      }
      if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
        SkiaRaster.HitFrame selected = timeline.select(event, surface, host, density, drawnFrame);
        if (selected == null) {
          pending.addLast(MotionEvent.obtain(event));
          pendingDownFrame = drawnFrame;
          root.postDelayed(inputTimeout, 48);
          return true;
        }
        return dispatchInFrame(event, nativeTouch, selected);
      }
    }
    return dispatchInFrame(event, nativeTouch, drawnFrame);
  }

  private static final NativeTouchDispatcher DEFERRED_TOUCH = ignored -> false;

  private void drainPending(boolean timeout) {
    if (pending.isEmpty()) return;
    SkiaRaster.HitFrame selected =
        timeout
            ? pendingDownFrame
            : timeline.select(pending.getFirst(), surface, host, density, pendingDownFrame);
    if (selected == null && !timeout) return;
    root.removeCallbacks(inputTimeout);
    pendingDownFrame = null;
    java.util.ArrayDeque<MotionEvent> events = new java.util.ArrayDeque<>(pending);
    pending.clear();
    try {
      while (!events.isEmpty()) {
        MotionEvent event = events.removeFirst();
        try {
          if (root.isAttachedToWindow() && recording[0] != null)
            dispatchInFrame(event, DEFERRED_TOUCH, selected);
        } finally {
          event.recycle();
        }
      }
    } finally {
      while (!events.isEmpty()) events.removeFirst().recycle();
    }
  }

  private boolean dispatchInFrame(
      MotionEvent event, NativeTouchDispatcher nativeTouch, SkiaRaster.HitFrame hitFrame) {
    int action = event.getActionMasked();
    if (action == MotionEvent.ACTION_DOWN) {
      cancelCapture();
      captureEnded = false;
      observingEmbedded = false;
      embeddedDisallowsIntercept = false;
      if (hitFrame != null && (hitFrame != drawnFrame || nativeTouch == DEFERRED_TOUCH)) {
        int[] record =
            SkiaRaster.embeddedTouchTarget(
                surface, host, event.getX() / density, event.getY() / density, density, hitFrame);
        if (record.length != 0) {
          capturedTarget = new SkiaGestureTarget(record, 0);
          capturedView = findEmbeddedView(capturedTarget.tag);
          captureEnded = capturedView == null;
          if (capturedView != null) capturedView.addOnAttachStateChangeListener(captureAttachment);
        }
      }
    }
    if (capturedView != null || captureEnded) nativeTouch = this::dispatchCaptured;
    if (action != MotionEvent.ACTION_DOWN && observingEmbedded) {
      if (action == MotionEvent.ACTION_MOVE && !embeddedDisallowsIntercept) {
        int result =
            SkiaRaster.touch(
                surface,
                host,
                1,
                event.getX() / density,
                event.getY() / density,
                event.getRawX() / density,
                event.getRawY() / density,
                event.getEventTime());
        if (result == SkiaRaster.SCROLLED) {
          observingEmbedded = false;
          ownsGesture = true;
          MotionEvent cancel = MotionEvent.obtain(event);
          try {
            cancel.setAction(MotionEvent.ACTION_CANCEL);
            nativeTouch.dispatch(cancel);
          } finally {
            cancel.recycle();
          }
          return true;
        }
      } else if (action == MotionEvent.ACTION_UP
          || action == MotionEvent.ACTION_CANCEL
          || action == MotionEvent.ACTION_POINTER_DOWN) {
        // Leave multi-touch streams with the native widget.
        cancelRasterTouch(event);
        observingEmbedded = false;
      }
      return nativeTouch.dispatch(event) || observingEmbedded;
    }
    return touch(event, hitFrame) || nativeTouch.dispatch(event) || observingEmbedded;
  }

  private boolean touch(MotionEvent event, SkiaRaster.HitFrame selected) {
    int action = event.getActionMasked();
    if (action != MotionEvent.ACTION_DOWN && !ownsGesture) return false;
    int phase;
    switch (action) {
      case MotionEvent.ACTION_DOWN:
        primaryPointerId = event.getPointerId(0);
        phase = 0;
        break;
      case MotionEvent.ACTION_POINTER_DOWN:
      case MotionEvent.ACTION_POINTER_UP:
        if (receiver != null
            && receiver.onSkiaTouch(event, gesturePath)
            && !recognizerOwnsGesture) {
          recognizerOwnsGesture = true;
          cancelRasterTouch(event);
        }
        if (action == MotionEvent.ACTION_POINTER_UP
            && event.getPointerId(event.getActionIndex()) == primaryPointerId) {
          if (!recognizerOwnsGesture) cancelRasterTouch(event);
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
          SkiaRaster.touchInFrame(
              surface,
              host,
              phase,
              event.getX() / density,
              event.getY() / density,
              event.getRawX() / density,
              event.getRawY() / density,
              event.getEventTime(),
              phase == 0 ? selected : null);
    }
    if (phase == 0) {
      observingEmbedded = result == SkiaRaster.EMBEDDED_SCROLL_CANDIDATE;
      ownsGesture = !observingEmbedded && result != SkiaRaster.IGNORED;
      if (ownsGesture) findGestureReceiver(event, selected);
    }
    if (phase == 3 || result == SkiaRaster.SCROLLED) {
      cancelRecognizer(event);
    } else if (phase < 2
        && receiver != null
        && receiver.onSkiaTouch(event, gesturePath)
        && !recognizerOwnsGesture) {
      recognizerOwnsGesture = true;
      SkiaRaster.touch(
          surface,
          host,
          3,
          event.getX() / density,
          event.getY() / density,
          event.getRawX() / density,
          event.getRawY() / density,
          event.getEventTime());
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
    SkiaRaster.touch(
        surface,
        host,
        3,
        event.getX() / density,
        event.getY() / density,
        event.getRawX() / density,
        event.getRawY() / density,
        event.getEventTime());
  }

  public static boolean updateAnimated(int surface, int tag, ReadableMap props) {
    float alpha = Float.NaN;
    float[] transform = null;
    if (props.hasKey("opacity"))
      alpha = props.isNull("opacity") ? 1 : (float) props.getDouble("opacity");
    if (props.hasKey("transform")) {
      double[] result = new double[16];
      if (!props.isNull("transform"))
        TransformHelper.processTransform(props.getArray("transform"), result);
      else result[0] = result[5] = result[10] = result[15] = 1;
      transform = new float[16];
      for (int i = 0; i < 16; ++i) transform[i] = (float) result[i];
    }
    return (!Float.isNaN(alpha) || transform != null)
        && SkiaRaster.animated(surface, tag, alpha, transform);
  }

  View findEmbeddedView(int tag) {
    View view = mountingManager.getViewForSkia(tag);
    if (view == null || view.getId() != tag) {
      return null;
    }
    // A pager can reparent a mounted view. Only its current host may draw or move it.
    for (ViewParent parent = view.getParent(); parent != null; parent = parent.getParent()) {
      if (parent == root) {
        return view;
      }
      synchronized (portals) {
        if (portals.containsKey(parent)) {
          return null;
        }
      }
    }
    return null;
  }

  private final Rect mEmbeddedClip = new Rect();

  private void updateEmbeddedGeometry(int[] entries, int start) {
    for (int offset = start; offset < entries.length - 1; ) {
      int i = offset;
      int shapeCount = entries[i + 7];
      offset += 8 + shapeCount * 8;
      View view = findEmbeddedView(entries[i]);
      if (view == null) continue;
      SkiaEmbeddedClip.update(view, entries, i + 8, shapeCount);
      view.offsetLeftAndRight(entries[i + 1] - view.getLeft());
      view.offsetTopAndBottom(entries[i + 2] - view.getTop());
      if (entries[i + 3] < 0) {
        if (view.getClipBounds(mEmbeddedClip)) view.setClipBounds(null);
      } else {
        mEmbeddedClip.set(entries[i + 3], entries[i + 4], entries[i + 5], entries[i + 6]);
        view.setClipBounds(mEmbeddedClip);
      }
    }
  }

  public boolean drawSurface(Canvas canvas) {
    return draw(canvas);
  }

  private boolean drewChildDirectly;

  public void invalidateDirectDrawing() {
    // A directly recorded child has no display list in the host's drawing commands.
    if (drewChildDirectly) root.invalidate();
  }

  public boolean draw(Canvas canvas) {
    drewChildDirectly = false;
    if (accessibility != null) accessibility.sceneChanged();
    int[] entries = SkiaRaster.frame(surface, host, density, recording);
    if (entries.length == 0) {
      drawnFrame = null;
      if (timeline != null) timeline.clear();
      return false;
    }
    SkiaRaster.HitFrame hitFrame = recording[0];
    int drawEnd = entries[entries.length - 1];
    updateEmbeddedGeometry(entries, drawEnd);
    int save = canvas.save();
    try {
      canvas.scale(density, density);
      for (int i = 1; i < drawEnd; i = entries[i]) drawBranch(canvas, entries, i);
    } finally {
      canvas.restoreToCount(save);
    }
    drawnFrame = hitFrame;
    if (timeline != null) {
      if (canvas.isHardwareAccelerated()) timeline.record(hitFrame);
      else timeline.clear();
    }
    if (entries[0] != 0) root.postInvalidateOnAnimation();
    return true;
  }

  private static float number(int[] e, int i) {
    return Float.intBitsToFloat(e[i]);
  }

  void drawEmbeddedChild(Canvas canvas, View child) {
    ViewParent parent = child.getParent();
    if (childDrawer == null
        || (parent != root && !(parent instanceof ReactViewGroup))
        || !canvas.isHardwareAccelerated()
        || !child.getMatrix().isIdentity()
        || child.getAlpha() != 1f
        || child.getZ() != 0f
        || child.getAnimation() != null) {
      drewChildDirectly = true;
      child.draw(canvas);
      return;
    }
    // The scene positioned the canvas. drawChild adds the child's origin in its real parent.
    canvas.translate(-child.getLeft(), -child.getTop());
    long time = root.getDrawingTime();
    if (parent == root) {
      childDrawer.drawSkiaChild(canvas, child, time);
    } else {
      ((ReactViewGroup) parent).drawSkiaChild(canvas, child, time);
    }
  }

  private void drawBranch(Canvas c, int[] e, int i) {
    // Opacity affects painting. Transparent descendants still participate in hit testing.
    float alpha = number(e, i + 7);
    if (alpha <= 0) return;
    int save = c.save();
    try {
      for (int j = 0; j < 9; j++) values[j] = number(e, i + 14 + j);
      matrix.setValues(values);
      c.concat(matrix);
      float w = number(e, i + 5), h = number(e, i + 6);
      boolean elevated = (e[i + 2] & ELEVATED_OUTLINE) != 0;
      int mode = e[i + 2] & ~ELEVATED_OUTLINE;
      if (elevated && Build.VERSION.SDK_INT >= 29 && c.isHardwareAccelerated()) {
        if (shadows == null) shadows = new ShadowCache();
        shadows.draw(c, e, i, density, alpha);
      }
      if (e[i + 4] != 0) {
        if (!c.clipRect(0, 0, w, h)) return;
        for (int j = 0; j < 4; j++) radii[2 * j] = radii[2 * j + 1] = number(e, i + 10 + j);
        if (radii[0] > 0 || radii[2] > 0 || radii[4] > 0 || radii[6] > 0) {
          path.rewind();
          path.addRoundRect(0, 0, w, h, radii, Path.Direction.CW);
          if (!c.clipPath(path)) return;
        }
      }
      if (alpha < 1) c.saveLayerAlpha(null, Math.round(255 * alpha));
      int tag = e[i + 1];
      if (mode == 2) {
        if (!c.quickReject(0, 0, w, h, Canvas.EdgeType.AA)) {
          View view = findEmbeddedView(tag);
          if (view != null && view.getVisibility() == View.VISIBLE) {
            c.scale(1 / density, 1 / density);
            drawEmbeddedChild(c, view);
          }
        }
        return;
      }
      if (mode == 3 && !c.quickReject(0, 0, w, h, Canvas.EdgeType.AA)) {
        fill.setColor(e[i + 3]);
        float tl = number(e, i + 10), tr = number(e, i + 11);
        float br = number(e, i + 12), bl = number(e, i + 13);
        if (tl == tr && tl == br && tl == bl) {
          if (tl == 0) c.drawRect(0, 0, w, h, fill);
          else c.drawRoundRect(0, 0, w, h, tl, tl, fill);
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
      if (mode == 1) drawTile(c, tag, e[i + 3], w, h);
      c.translate(-number(e, i + 8), -number(e, i + 9));
      for (int child = i + HEADER + (elevated ? 2 : 0); child < e[i]; child = e[child])
        drawBranch(c, e, child);
    } finally {
      c.restoreToCount(save);
    }
  }

  // Work in node-local pixels. A scroll changes the viewport, not the contents of the bitmap.
  static void expandRasterBounds(Rect bounds, int width, int height) {
    if ((long) width * height <= 65536 && width <= 2048 && height <= 2048) {
      bounds.set(0, 0, width, height);
      return;
    }
    // Keep texture dimensions stable as the viewport crosses a step boundary.
    final int step = 128;
    long columns = ((long) bounds.width() + 2 * (step - 1)) / step;
    long rows = ((long) bounds.height() + 2 * (step - 1)) / step;
    bounds.left -= bounds.left % step;
    bounds.top -= bounds.top % step;
    bounds.right = (int) Math.min(width, bounds.left + columns * step);
    bounds.bottom = (int) Math.min(height, bounds.top + rows * step);
  }

  private long tracedRasterPixels;
  private long tracedGpuRasterPixels;

  private void drawTile(Canvas c, int tag, int revision, float w, float h) {
    if (!c.getClipBounds(clip) || !clip.intersect(0, 0, (int) Math.ceil(w), (int) Math.ceil(h)))
      return;
    clip.set(
        (int) Math.floor(clip.left * density),
        (int) Math.floor(clip.top * density),
        (int) Math.ceil(Math.min(w, clip.right) * density),
        (int) Math.ceil(Math.min(h, clip.bottom) * density));
    if (clip.isEmpty()) return;
    Tile tile = tiles.get(tag);
    if (tile == null
        || tile.revision != revision
        || !tile.bounds.contains(clip)
        || (tile.hardware && !c.isHardwareAccelerated())) {
      expandRasterBounds(clip, (int) Math.ceil(w * density), (int) Math.ceil(h * density));
      Bitmap pixels = null;
      if (Build.VERSION.SDK_INT >= 29 && c.isHardwareAccelerated()) {
        SkiaGpuRaster gpu = mountingManager.getSkiaGpuRaster();
        if (gpu != null) {
          pixels = gpu.draw(surface, tag, revision, density, clip);
        }
      }
      boolean hardware = pixels != null;
      if (!hardware) {
        pixels = Bitmap.createBitmap(clip.width(), clip.height(), Bitmap.Config.ARGB_8888);
        if (!SkiaRaster.rasterNode(surface, tag, revision, pixels, density, clip.left, clip.top)) {
          return;
        }
      }
      tile = new Tile(clip, revision, pixels, hardware);
      tiles.put(tag, tile);
      if (Build.VERSION.SDK_INT >= 29 && Trace.isEnabled()) {
        long area = (long) clip.width() * clip.height();
        if (hardware) {
          tracedGpuRasterPixels += area;
          Trace.setCounter("Fabric Skia GPU raster pixels " + host, tracedGpuRasterPixels);
        } else {
          tracedRasterPixels += area;
          Trace.setCounter("Fabric Skia raster pixels " + host, tracedRasterPixels);
        }
      }
    }
    destination.set(
        tile.bounds.left / density,
        tile.bounds.top / density,
        tile.bounds.right / density,
        tile.bounds.bottom / density);
    c.drawBitmap(tile.pixels, null, destination, paint);
  }
}
