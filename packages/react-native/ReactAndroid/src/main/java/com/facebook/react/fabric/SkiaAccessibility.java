/**
 * This source code is licensed under the MIT license found in the LICENSE file in the root
 * directory of this source tree.
 */
package com.facebook.react.fabric;

import android.content.Context;
import android.graphics.Rect;
import android.os.Bundle;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityManager;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeProvider;
import androidx.annotation.Nullable;
import androidx.core.view.accessibility.AccessibilityNodeInfoCompat;
import com.facebook.proguard.annotations.DoNotStrip;
import com.facebook.react.uimanager.ReactAccessibilityDelegate;
import java.util.LinkedHashMap;
import java.util.Map;

/** Exposes visible scene content alongside the host's native accessibility children. */
@DoNotStrip
final class SkiaAccessibility extends AccessibilityNodeProvider {
  private static final int NONE = Integer.MIN_VALUE;
  // Shared with skia::SemanticFlag.
  private static final int TEXT = 1,
      CLICK = 2,
      DISABLED = 4,
      SELECTED = 8,
      CHECKABLE = 16,
      CHECKED = 32,
      FORWARD = 64,
      BACKWARD = 128;
  private final ViewGroup view;
  private final int surface, host;
  private final float density;
  private final AccessibilityManager manager;
  private final Map<Integer, Node> nodes = new LinkedHashMap<>();
  private final Rect viewport = new Rect();
  private final int[] screen = new int[2];
  private boolean dirty = true;
  private boolean pending;
  boolean initializingHost;
  private int focused = NONE;
  private int hovered = NONE;

  private static final class Node {
    final Rect bounds;
    final String label, role;
    final int flags;

    Node(Rect bounds, String label, String role, int flags) {
      this.bounds = bounds;
      this.label = label;
      this.role = role;
      this.flags = flags;
    }

    boolean has(int flag) {
      return (flags & flag) != 0;
    }
  }

  SkiaAccessibility(ViewGroup view, int surface, int host) {
    this.view = view;
    this.surface = surface;
    this.host = host;
    density = view.getResources().getDisplayMetrics().density;
    manager =
        (AccessibilityManager) view.getContext().getSystemService(Context.ACCESSIBILITY_SERVICE);
  }

  @DoNotStrip
  private void add(
      int tag,
      float left,
      float top,
      float right,
      float bottom,
      String label,
      String role,
      int flags) {
    Rect bounds =
        new Rect(
            (int) Math.floor(left * density),
            (int) Math.floor(top * density),
            (int) Math.ceil(right * density),
            (int) Math.ceil(bottom * density));
    if (bounds.intersect(viewport)) nodes.put(tag, new Node(bounds, label, role, flags));
  }

  private void refresh() {
    if (!dirty) return;
    dirty = false;
    nodes.clear();
    if (view.getLocalVisibleRect(viewport)) SkiaRaster.semantics(surface, host, this);
    if (focused != NONE && !nodes.containsKey(focused)) {
      send(focused, AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED);
      focused = NONE;
    }
    if (!nodes.containsKey(hovered)) hovered = NONE;
  }

  private final Runnable notifyChange = this::notifyContentChanged;

  private void notifyContentChanged() {
    pending = false;
    if (!manager.isEnabled() || !view.isAttachedToWindow()) return;
    view.sendAccessibilityEvent(AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED);
  }

  void sceneChanged() {
    dirty = true;
    if (!pending && manager.isEnabled() && view.isAttachedToWindow()) {
      pending = view.postDelayed(notifyChange, 100);
    }
  }

  void release() {
    view.removeCallbacks(notifyChange);
    pending = false;
    nodes.clear();
    focused = hovered = NONE;
  }

  @Override
  public @Nullable AccessibilityNodeInfo createAccessibilityNodeInfo(int id) {
    refresh();
    if (id == HOST_VIEW_ID) {
      AccessibilityNodeInfo info = AccessibilityNodeInfo.obtain(view);
      // Let Android add embedded native children using its visibility and traversal rules.
      initializingHost = true;
      try {
        view.onInitializeAccessibilityNodeInfo(info);
      } finally {
        initializingHost = false;
      }
      for (int tag : nodes.keySet()) info.addChild(view, tag);
      return info;
    }
    Node node = nodes.get(id);
    if (node == null) return null;
    AccessibilityNodeInfo info = AccessibilityNodeInfo.obtain();
    info.setSource(view, id);
    info.setParent(view);
    info.setPackageName(view.getContext().getPackageName());
    info.setClassName(node.has(TEXT) ? "android.widget.TextView" : "android.view.ViewGroup");
    if (!node.role.isEmpty()) {
      for (ReactAccessibilityDelegate.AccessibilityRole role :
          ReactAccessibilityDelegate.AccessibilityRole.values()) {
        if (role.name().equalsIgnoreCase(node.role)) {
          ReactAccessibilityDelegate.setRole(
              AccessibilityNodeInfoCompat.wrap(info), role, view.getContext());
          break;
        }
      }
    }
    if (node.has(TEXT)) info.setText(node.label);
    else if (!node.label.isEmpty()) info.setContentDescription(node.label);
    info.setBoundsInParent(node.bounds);
    Rect absolute = new Rect(node.bounds);
    view.getLocationOnScreen(screen);
    absolute.offset(screen[0], screen[1]);
    info.setBoundsInScreen(absolute);
    info.setVisibleToUser(view.isShown());
    info.setEnabled(!node.has(DISABLED));
    info.setFocusable(true);
    info.setSelected(node.has(SELECTED));
    info.setCheckable(node.has(CHECKABLE));
    info.setChecked(node.has(CHECKED));
    info.setClickable(node.has(CLICK));
    if (node.has(CLICK) && !node.has(DISABLED)) info.addAction(AccessibilityNodeInfo.ACTION_CLICK);
    info.setScrollable(node.has(FORWARD | BACKWARD));
    if (node.has(FORWARD)) info.addAction(AccessibilityNodeInfo.ACTION_SCROLL_FORWARD);
    if (node.has(BACKWARD)) info.addAction(AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD);
    info.setAccessibilityFocused(focused == id);
    info.addAction(
        focused == id
            ? AccessibilityNodeInfo.ACTION_CLEAR_ACCESSIBILITY_FOCUS
            : AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS);
    return info;
  }

  @Override
  public @Nullable AccessibilityNodeInfo findFocus(int focus) {
    refresh();
    return focus == AccessibilityNodeInfo.FOCUS_ACCESSIBILITY && focused != NONE
        ? createAccessibilityNodeInfo(focused)
        : null;
  }

  @Override
  public boolean performAction(int id, int action, Bundle arguments) {
    if (id == HOST_VIEW_ID) return view.performAccessibilityAction(action, arguments);
    refresh();
    Node node = nodes.get(id);
    if (node == null) return false;
    switch (action) {
      case AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS:
        if (focused == id) return false;
        if (focused != NONE)
          send(focused, AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED);
        focused = id;
        send(id, AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUSED);
        view.invalidate();
        return true;
      case AccessibilityNodeInfo.ACTION_CLEAR_ACCESSIBILITY_FOCUS:
        if (focused != id) return false;
        focused = NONE;
        send(id, AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED);
        view.invalidate();
        return true;
      case AccessibilityNodeInfo.ACTION_CLICK:
        if (!node.has(CLICK) || !SkiaRaster.semanticAction(surface, id, CLICK)) return false;
        send(id, AccessibilityEvent.TYPE_VIEW_CLICKED);
        return true;
      case AccessibilityNodeInfo.ACTION_SCROLL_FORWARD:
      case AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD:
        int direction = action == AccessibilityNodeInfo.ACTION_SCROLL_FORWARD ? FORWARD : BACKWARD;
        return node.has(direction) && SkiaRaster.semanticAction(surface, id, direction);
      default:
        return false;
    }
  }

  boolean hover(MotionEvent e) {
    if (!manager.isTouchExplorationEnabled()) return false;
    int next = NONE;
    switch (e.getActionMasked()) {
      case MotionEvent.ACTION_HOVER_ENTER:
      case MotionEvent.ACTION_HOVER_MOVE:
        refresh();
        for (Map.Entry<Integer, Node> entry : nodes.entrySet()) {
          if (entry.getValue().bounds.contains((int) e.getX(), (int) e.getY()))
            next = entry.getKey();
        }
        break;
      case MotionEvent.ACTION_HOVER_EXIT:
        break;
      default:
        return false;
    }
    int previous = hovered;
    hovered = next;
    if (next != previous) {
      if (next != NONE) send(next, AccessibilityEvent.TYPE_VIEW_HOVER_ENTER);
      if (previous != NONE) send(previous, AccessibilityEvent.TYPE_VIEW_HOVER_EXIT);
    }
    return next != NONE || previous != NONE;
  }

  boolean sendEventForTag(int tag, int type) {
    // A JS request can arrive between a mount and the host's next draw.
    dirty = true;
    refresh();
    if (!nodes.containsKey(tag)) return false;
    if (type == AccessibilityEvent.TYPE_VIEW_FOCUSED && manager.isTouchExplorationEnabled()) {
      performAction(tag, AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS, null);
    }
    send(tag, type);
    return true;
  }

  private void send(int id, int type) {
    if (view.getParent() == null || !manager.isEnabled()) return;
    AccessibilityEvent event = AccessibilityEvent.obtain(type);
    event.setPackageName(view.getContext().getPackageName());
    event.setClassName(View.class.getName());
    event.setSource(view, id);
    Node node = nodes.get(id);
    if (node != null) event.setContentDescription(node.label);
    view.getParent().requestSendAccessibilityEvent(view, event);
  }
}
