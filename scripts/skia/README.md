# Skia Fabric surfaces

Run `scripts/skia/bootstrap.sh` from the repository root before configuring CMake or installing pods. It installs the pinned Skia headers and native archives under `packages/react-native/ReactCommon/skia-vendor` after verifying their checksums. Build React Native from source on both platforms. For RNTester on iOS, install pods with `RCT_USE_PREBUILT_RNCORE=0`.

Set the initial surface property `fabricRenderer` to `"skia"` to select the renderer. Omitting the property uses the platform renderer. The selection applies for the lifetime of the surface.

After installing RNTester, open the comparison on a simulator or connected Android device:

```sh
xcrun simctl launch --terminate-running-process booted com.meta.RNTester.localDevelopment -fabricRenderer both
adb shell am start -S -n com.facebook.react.uiapp/.RNTesterActivity --es fabricRenderer both
```

Use `skia` or `native` to exercise one surface at a time. Change the sample width to check text wrapping and rounded clipping. Press the counter to verify that each surface handles its own touches. Select **Show native controls**, toggle the switch and enter text to check that the embedded input remains interactive under its parent's transform.
