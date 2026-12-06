/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

@file:OptIn(FrameworkAPI::class)
@file:Suppress("DEPRECATION")

package com.facebook.react.fabric

import android.graphics.Canvas
import android.graphics.Rect
import android.os.Looper
import android.view.View
import android.widget.FrameLayout
import com.facebook.react.ReactRootView
import com.facebook.react.bridge.JavaOnlyMap
import com.facebook.react.bridge.ReactTestHelper
import com.facebook.react.common.annotations.FrameworkAPI
import com.facebook.react.fabric.mounting.MountingManager
import com.facebook.react.fabric.mounting.MountingManager.MountItemExecutor
import com.facebook.react.fabric.mounting.SurfaceMountingManager
import com.facebook.react.internal.featureflags.ReactNativeFeatureFlagsForTests
import com.facebook.react.runtime.ReactSurfaceImpl
import com.facebook.react.runtime.ReactSurfaceView
import com.facebook.react.uimanager.ThemedReactContext
import com.facebook.react.uimanager.ViewManager
import com.facebook.react.uimanager.ViewManagerRegistry
import com.facebook.react.views.view.ReactViewGroup
import com.facebook.react.views.view.ReactViewManager
import com.facebook.testutils.shadows.ShadowSoLoader
import org.assertj.core.api.Assertions.assertThat
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.mockito.Mockito.verifyNoInteractions
import org.mockito.kotlin.clearInvocations
import org.mockito.kotlin.doNothing
import org.mockito.kotlin.mock
import org.mockito.kotlin.spy
import org.mockito.kotlin.verify
import org.mockito.kotlin.whenever
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config

/**
 * Tests for [SurfaceMountingManager] view lifecycle around preallocateView, deleteView, and
 * createView.
 *
 * The key scenario is the interaction between view preallocation and destroyUnmountedShadowNode
 * (D98729251): when a preallocated view is destroyed (e.g. from a superseded concurrent render),
 * and then a new Create mount item is emitted for the same tag, the view must be recreated.
 *
 * NOTE: These tests verify Java-side behavior only. The C++ fix in FabricMountingManager (erasing
 * from allocatedViewRegistry_ in destroyUnmountedShadowNode) ensures the Create mount item is
 * emitted in the first place. That behavior requires native code and is not testable via
 * Robolectric.
 *
 * See T223288217.
 */
@RunWith(RobolectricTestRunner::class)
@Config(shadows = [ShadowSoLoader::class])
class SurfaceMountingManagerTest {
  private lateinit var mountingManager: MountingManager
  private lateinit var themedReactContext: ThemedReactContext
  private val surfaceId = 1

  @Before
  fun setUp() {
    ReactNativeFeatureFlagsForTests.setUp()
    val reactContext = ReactTestHelper.createTestReactApplicationContext()
    themedReactContext = ThemedReactContext(reactContext, reactContext, null, -1)
    mountingManager =
        MountingManager(
            ViewManagerRegistry(listOf<ViewManager<*, *>>(ReactViewManager())),
            MountItemExecutor {},
        )
  }

  private fun startSurface(): SurfaceMountingManager {
    val rootView = ReactRootView(themedReactContext)
    mountingManager.startSurface(surfaceId, themedReactContext, rootView)
    return mountingManager.getSurfaceManagerEnforced(surfaceId, "test")
  }

  @Test
  fun rasterCacheCoversSuccessiveViewportsWithoutAllocatingTheWholeParagraph() {
    val cached = Rect()
    var generatedPixels = 0L
    var misses = 0
    for (y in 0..256) {
      val visible = Rect(0, y, 343, y + 160)
      if (!cached.contains(visible)) {
        cached.set(visible)
        SkiaFrame.expandRasterBounds(cached, 343, 4096)
        generatedPixels += cached.width().toLong() * cached.height()
        misses++
      }
      assertThat(cached.contains(visible)).isTrue()
    }
    assertThat(misses).isEqualTo(2)
    assertThat(generatedPixels).isLessThan(257L * 343 * 160 / 10)

    val first = Rect(0, 0, 343, 160)
    val returning = Rect(0, 100, 343, 260)
    SkiaFrame.expandRasterBounds(first, 343, 4096)
    SkiaFrame.expandRasterBounds(returning, 343, 4096)
    assertThat(returning).isEqualTo(first)

    val edge = Rect(340, 4090, 343, 4095)
    SkiaFrame.expandRasterBounds(edge, 343, 4095)
    assertThat(edge).isEqualTo(Rect(256, 3968, 343, 4095))
  }

  @Test
  fun stoppingSurfaceReleasesSkiaFrameFromRetainedRoot() {
    val root = ReactSurfaceView(themedReactContext, mock<ReactSurfaceImpl>())
    val platformProvider = root.accessibilityNodeProvider
    val surface = mountingManager.startSurface(surfaceId, themedReactContext, root)
    root.attachSkiaFrame(surfaceId, surface)
    shadowOf(Looper.getMainLooper()).idle()
    assertThat(root.accessibilityNodeProvider).isNotNull().isNotSameAs(platformProvider)

    mountingManager.stopSurface(surfaceId)
    shadowOf(Looper.getMainLooper()).idle()
    assertThat(root.accessibilityNodeProvider).isSameAs(platformProvider)
  }

  @Test
  fun embeddedChildUsesItsMountingParentAfterReparenting() {
    val root = FrameLayout(themedReactContext)
    val nested = ReactViewGroup(themedReactContext)
    val rootDrawer = mock<SkiaFrame.ChildDrawer>()
    val frame = SkiaFrame(root, surfaceId, surfaceId, startSurface(), rootDrawer)
    val canvas = mock<Canvas>()
    whenever(canvas.isHardwareAccelerated).thenReturn(true)
    val child = View(themedReactContext)
    root.addView(nested)
    nested.addView(child)
    child.layout(18, 25, 58, 65)

    frame.drawEmbeddedChild(canvas, child)

    verify(canvas).translate(-18f, -25f)
    verifyNoInteractions(rootDrawer)

    nested.removeView(child)
    root.addView(child)
    frame.drawEmbeddedChild(canvas, child)
    verify(rootDrawer).drawSkiaChild(canvas, child, root.drawingTime)
  }

  @Test
  fun directlyDrawnEmbeddedChildCanInvalidateItsHost() {
    val root = spy(FrameLayout(themedReactContext))
    val child = spy(View(themedReactContext))
    val canvas = mock<Canvas>()
    val rootDrawer = mock<SkiaFrame.ChildDrawer>()
    val frame = SkiaFrame(root, surfaceId, surfaceId, startSurface(), rootDrawer)
    root.addView(child)
    doNothing().whenever(child).draw(canvas)
    clearInvocations(root)

    frame.drawEmbeddedChild(canvas, child)
    frame.invalidateDirectDrawing()

    verify(child).draw(canvas)
    verify(root).invalidate()
    verifyNoInteractions(rootDrawer)
  }

  @Test
  fun embeddedViewLookupFollowsReparentingAndTagReuse() {
    val surface = startSurface()
    val first = FrameLayout(themedReactContext)
    val second = FrameLayout(themedReactContext)
    val firstFrame = SkiaFrame(first, surfaceId, 11, surface)
    val secondFrame = SkiaFrame(second, surfaceId, 12, surface)
    val outer = FrameLayout(themedReactContext)
    outer.addView(first)
    outer.addView(second)
    val rootFrame = SkiaFrame(outer, surfaceId, surfaceId, surface)
    val tag = 42
    surface.createView("RCTView", tag, JavaOnlyMap.of(), null, null, true)
    val child = surface.getView(tag)
    assertThat(firstFrame.findEmbeddedView(tag)).isNull()
    first.addView(child)
    assertThat(rootFrame.findEmbeddedView(tag)).isNull()
    assertThat(firstFrame.findEmbeddedView(tag)).isSameAs(child)
    first.removeView(child)
    second.addView(child)
    assertThat(firstFrame.findEmbeddedView(tag)).isNull()
    assertThat(secondFrame.findEmbeddedView(tag)).isSameAs(child)
    second.removeView(child)
    surface.deleteView(tag)
    assertThat(secondFrame.findEmbeddedView(tag)).isNull()
    surface.createView("RCTView", tag, JavaOnlyMap.of(), null, null, true)
    val replacement = surface.getView(tag)
    first.addView(replacement)
    assertThat(firstFrame.findEmbeddedView(tag)).isSameAs(replacement)
    assertThat(secondFrame.findEmbeddedView(tag)).isNull()
  }

  @Test
  fun preallocateView_createsView() {
    val smm = startSurface()
    smm.preallocateView("RCTView", 42, JavaOnlyMap.of(), null, true)
    assertThat(smm.getViewExists(42)).isTrue()
  }

  @Test
  fun deleteView_removesPreallocatedView() {
    val smm = startSurface()
    smm.preallocateView("RCTView", 42, JavaOnlyMap.of(), null, true)
    smm.deleteView(42)
    assertThat(smm.getViewExists(42)).isFalse()
  }

  /**
   * Verifies the Java side of the scenario fixed by D98729251:
   * 1. preallocateView creates the view
   * 2. deleteView removes it (simulating destroyUnmountedShadowNode)
   * 3. createView recreates it (the C++ fix ensures this Create is actually emitted)
   * 4. addViewAt succeeds with the recreated view
   */
  @Test
  fun createView_succeedsAfterPreallocateAndDelete() {
    val smm = startSurface()

    smm.preallocateView("RCTView", 42, JavaOnlyMap.of(), null, true)
    assertThat(smm.getViewExists(42)).isTrue()

    smm.deleteView(42)
    assertThat(smm.getViewExists(42)).isFalse()

    smm.createView("RCTView", 42, JavaOnlyMap.of(), null, null, true)
    assertThat(smm.getViewExists(42)).isTrue()

    smm.addViewAt(surfaceId, 42, 0)
    assertThat(smm.getView(42)).isNotNull()
  }

  /** createView is a no-op when the view already exists from preallocate (normal case). */
  @Test
  fun createView_isIdempotentWhenPreallocated() {
    val smm = startSurface()

    smm.preallocateView("RCTView", 42, JavaOnlyMap.of(), null, true)
    val viewBefore = smm.getView(42)

    smm.createView("RCTView", 42, JavaOnlyMap.of(), null, null, true)
    assertThat(smm.getView(42)).isSameAs(viewBefore)
  }

  /** Calling deleteView twice should not crash — second call logs a soft exception. */
  @Test
  fun deleteView_isIdempotent() {
    val smm = startSurface()
    smm.preallocateView("RCTView", 42, JavaOnlyMap.of(), null, true)
    smm.deleteView(42)
    smm.deleteView(42)
    assertThat(smm.getViewExists(42)).isFalse()
  }

  /** createView works for a tag that was never preallocated (normal non-preallocated path). */
  @Test
  fun createView_afterDeleteWithoutPreallocate() {
    val smm = startSurface()

    smm.createView("RCTView", 42, JavaOnlyMap.of(), null, null, true)
    assertThat(smm.getViewExists(42)).isTrue()

    smm.deleteView(42)
    assertThat(smm.getViewExists(42)).isFalse()

    smm.createView("RCTView", 42, JavaOnlyMap.of(), null, null, true)
    assertThat(smm.getViewExists(42)).isTrue()
  }

  /**
   * Validates the fix works with multiple concurrent tag recycling — the real-world scenario with
   * concurrent renders where several preallocated views are destroyed.
   */
  @Test
  fun preallocateAndDeleteMultipleTags_thenRecreate() {
    val smm = startSurface()

    smm.preallocateView("RCTView", 42, JavaOnlyMap.of(), null, true)
    smm.preallocateView("RCTView", 43, JavaOnlyMap.of(), null, true)
    smm.preallocateView("RCTView", 44, JavaOnlyMap.of(), null, true)

    smm.deleteView(42)
    smm.deleteView(43)
    smm.deleteView(44)

    for (tag in intArrayOf(42, 43, 44)) {
      assertThat(smm.getViewExists(tag)).isFalse()
      smm.createView("RCTView", tag, JavaOnlyMap.of(), null, null, true)
      assertThat(smm.getViewExists(tag)).isTrue()
      smm.addViewAt(surfaceId, tag, 0)
      assertThat(smm.getView(tag)).isNotNull()
    }
  }

  /** Calling preallocateView twice with the same tag is a no-op (same view returned). */
  @Test
  fun preallocateView_isIdempotent() {
    val smm = startSurface()

    smm.preallocateView("RCTView", 42, JavaOnlyMap.of(), null, true)
    val viewBefore = smm.getView(42)

    smm.preallocateView("RCTView", 42, JavaOnlyMap.of(), null, true)
    assertThat(smm.getView(42)).isSameAs(viewBefore)
  }

  /** preallocateView recreates a view after it was preallocated and then deleted. */
  @Test
  fun deleteView_thenPreallocateView_recreatesView() {
    val smm = startSurface()

    smm.preallocateView("RCTView", 42, JavaOnlyMap.of(), null, true)
    assertThat(smm.getViewExists(42)).isTrue()

    smm.deleteView(42)
    assertThat(smm.getViewExists(42)).isFalse()

    smm.preallocateView("RCTView", 42, JavaOnlyMap.of(), null, true)
    assertThat(smm.getViewExists(42)).isTrue()
  }
}
