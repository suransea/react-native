# Skia Fabric surfaces

The default source build uses the platform renderer. To include Skia, run `scripts/skia/bootstrap.sh` from the repository root before configuring CMake or installing pods. It installs the pinned Skia headers and native archives under `packages/react-native/ReactCommon/skia-vendor` after verifying their checksums. On Android, build React Native from source with the Gradle property `reactNativeSkiaEnabled=true`. On iOS, run pod install with `RCT_ENABLE_SKIA=1 RCT_USE_PREBUILT_RNCORE=0`.

For an arm64 Android device, build RNTester from the repository root with the pinned stable Hermes release:

```sh
./gradlew :packages:rn-tester:android:app:assembleRelease \
  -Preact.internal.useHermesStable=true \
  -PreactNativeArchitectures=arm64-v8a \
  -PreactNativeSkiaEnabled=true
```

Set the initial surface property `fabricRenderer` to `"skia"` to select the renderer. Omitting the property, or requesting Skia in a native-only build, uses the platform renderer. The selection applies for the lifetime of the surface.

### Native components on a Skia surface

Fabric keeps the platform component for component types outside the scene renderer's built-in view, paragraph, image and scroll components. A native leaf such as a text input receives platform focus, IME and native events. The surface handles the paint order and chooses whether the touch belongs to an embedded control or an overlapping virtual node. A custom leaf does not need a renderer-specific component name.

A Fabric component that mounts its children in separate native holders or windows can set `ShadowNodeTraits::Trait::HostsChildrenSeparately` in its shadow node's `BaseTraits()`. A component with a generated shadow node can set the same trait in its registered component descriptor's `getTraits()` override, preserving the base descriptor's other traits. Its mounted children are then available to the native container. On Android, a projected React view group hosts the Skia content in that holder. On iOS, a mounted Fabric view or scroll content view can host its own Skia content inside the native container’s view controller or window. The mounted host provides coordinates for painting, hit testing and accessibility. A native scroll view continues to own its content offset and pan gesture. The content host rasterizes its visible region with a scrolling margin on both CPU and Metal. Components that require a particular wrapper to survive Fabric view flattening should also preserve that wrapper, for example with `collapsable={false}`.

When integrating a native component, exercise the boundary it uses:

| Component | Verify |
| --- | --- |
| Text input | Tap the exposed input, type with the keyboard, then tap an overlapping React button. Check focus and which callback fires. |
| Pager or other native child holder | Change pages, scroll inside a page, then return after the holder recycles. Check the selected page, scroll position and touch target. |
| Web view | Tap and scroll web content, cover part of it with a React control, then dismiss and reopen it. Check both the covered and exposed regions. |

A component that presents another window controls that window’s stacking and input. Test overlays inside the window that owns the content.

On Android, images with multiple candidate sources, custom HTTP headers, a request body, a non-GET method or a non-default cache policy use the native React Native image view. Updating the source can switch the same image between native and scene rendering.

### Rendering backends

On iOS, set the initial property `fabricSkiaBackend` to `"gpu"` on a Skia surface to request Metal. The renderer groups consecutive Skia content between embedded UIKit views and presents those groups in the same Core Animation transaction as the native views. A single Skia layer with stable geometry can present directly from the Metal command buffer when the frame contains no native views. If a frame cannot be presented with Metal, the surface draws it with the CPU backend. The `Present frame` signpost in the `org.reactnative.fabric` subsystem reports the backend used for each frame. In RNTester, pass `-fabricRenderer skia -fabricSkiaBackend gpu` to exercise this path.

On Android 10 and later, the same `fabricSkiaBackend` setting requests OpenGL ES for retained content such as paragraphs. Skia draws each changed tile into a hardware buffer. Android's hardware canvas composites the bitmap alongside native controls. The renderer waits for each new GPU tile to finish before sharing it with Android and reuses it across frames. Software canvases and unsupported buffers use CPU rasterization. In RNTester, add `--es fabricSkiaBackend gpu` to the Android command below. In a Perfetto trace with app tracing enabled, `Fabric Skia GPU raster pixels` counts generated GPU pixels and `Fabric Skia raster pixels` counts generated CPU pixels.

On Android 15 (API 35) and later, hardware-accelerated surfaces use presentation fences to select the geometry visible when a touch began. If a pending frame could change the target, the host briefly queues the gesture in event order. When an earlier frame owns the touch, the host sends events to the embedded control in that frame's local coordinates. Older Android versions and software rendering use the last drawn geometry. The input queue also falls back to the geometry recorded at touch-down when it reaches its size or time limit.

On iOS, Metal surfaces use drawable presentation times to select geometry at touch-down. A frame containing multiple drawables needs a common presentation time. When timing is unavailable, the scene falls back to recorded geometry. UIKit continues tracking an embedded control across layout updates. On both platforms, touching a recorded target that Fabric has already removed consumes the press, including when a replacement has the same React tag.

The RNTester headings show the requested renderers. Install a Skia-enabled RNTester build to compare both backends on a simulator or a connected Android device:

```sh
xcrun simctl launch --terminate-running-process booted com.meta.RNTester.localDevelopment -fabricRenderer both
adb shell am start -S -n com.facebook.react.uiapp/.RNTesterActivity --es fabricRenderer both
```

Use `skia` or `native` to exercise one surface at a time. Tap **Resize** inside the paragraph twice. The reported line count should change and then return to its original value, with the mixed-script text preserved. Press the counter to check that each surface handles its own touches. Long press either counter to fade the orange strip on its own surface. Long press again to restore it. Tap just outside either horizontal edge of the counter, within its 8-point hit area, and verify that its count increases.

On iOS and hardware-accelerated Android 10 or later, the counter casts a shadow below its rounded background. Android uses the system light source for the elevation shadow of a virtual view with a background or border. Tapping the shadow below the button should leave the count unchanged. Pressing the button once clips its shadow at the parent boundary. Pressing it again restores the shadow.

Under **Show native controls**, tap the orange background exposed at the top-left corner of the input. On the Skia surface, **Background presses** should increase and the keyboard should stay closed. Tap the blue overlay on the right side of the input. Its count should increase and the keyboard should stay closed. Tap the uncovered center of the input to type, then toggle the switch to exercise the transformed controls. On Android, drag upward starting on the switch to reveal **End of scroll area**. The drag should scroll the list and preserve the switch value. On iOS, start an upward swipe on the exposed multiline editor. Its internal scrolling is disabled, so the surrounding list should reveal **End of scroll area**. Reopen the demo and tap the same editor to check keyboard focus.

Select **Show scrollable native modal** to open a scroll view in a native modal. **Jump to last row** should reveal row 40. **Return to first row** should restore the initial position. In the iOS view hierarchy, the Skia modal should contain its native scroll and content views with no paragraph UIViews. Its rows and buttons should still appear in the accessibility hierarchy.

Under **Show native controls**, select **Show long paragraph** and **Scroll to 120**. Use **Redraw paragraph** to remount the mixed-script text at the same offset. The visible lines and emoji should stay in place. **Scroll to top** should restore the initial lines. With a screen reader enabled, activate **Focus paragraph** to move accessibility focus to the visible paragraph.
