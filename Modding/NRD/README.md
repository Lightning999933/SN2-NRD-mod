# Subnautica 2 NRD

On game changelist 138154, run `Launch-NRD.cmd` from the game directory with Steam running. The launcher starts the installed game in D3D12 and loads NRD. It uses the game's stock shaders and leaves game files and settings on disk untouched. NRD reflections, short-range AO, and HWRT MegaLights denoising are enabled wherever the game supplies a supported pass. Start the game normally from Steam for a session with native filtering.

The bridge runs NRD 4.18 `RELAX_SPECULAR` on opaque and front-layer translucent Lumen reflection radiance and reflection-ray hit distance, with depth, normals, roughness and motion guides. Unreal first writes its normal temporal result. The bridge substitutes NRD's result for supported D3D12 views before Unreal's spatial pass reads it. The spatial pass, its native history count, and the rest of reflection composition still run. This version adds GPU work. It only processes the graphics queue, so `Launch-NRD.cmd` sets `r.Lumen.Reflections.AsyncCompute=0` for the session.

The loader checks the executable SHA-256 before attach. The renderer hook accepts single-slice opaque and front-layer reflection passes with full-size guides and a perspective view. A GPU backend error returns that layer to native filtering for the session. A camera cut, frame discontinuity or view extent change starts fresh NRD history. Dispatch counts are in `Build/SN2NRD.log`.

If NRD loads but the log has no dispatches, check the game's reflection and global illumination quality. Enable Lumen reflections and front-layer translucency for the reflection passes, and use full-resolution screen-space short-range AO for the AO pass. The launcher preserves the game's quality preset.

## Runtime console controls

Launch with the bridge loaded and enter these in the game's console. The 38 shared names, types and defaults match the ARK NRD bridge. Settings apply to subsequent passes and last for the session. Fractional values are supported for the same variables as in ARK, including `r.NRD.PrepassRadius`. Pass-specific overrides take precedence over these shared controls.

### Per-pass controls

| Namespace | Pass |
| --- | --- |
| `r.NRD.RTR.*` | Opaque Lumen reflections |
| `r.NRD.RTR.T.*` | Front-layer translucent Lumen reflections |
| `r.NRD.RTAO.*` | Lumen screen-space short-range AO |
| `r.NRD.MegaLights.*` | HWRT MegaLights diffuse |
| `r.NRD.MegaLights.Specular.*` | HWRT MegaLights specular |

Append a suffix from the shared controls below to tune one pass. For example, `r.NRD.RTR.T.MaxFrames 12` changes only translucent reflections. `r.NRD.RTR.T.MaxFrames -1` returns that pass to the shared history limit. All five passes accept `Enable`, `ResetHistory`, `Weight` and the filter controls from `MaxFrames` through `DisocclusionThreshold`. A local `Enable 0` or `Enable 1` overrides the older feature switch for that pass. `-1` restores inheritance for an override. Change a local `ResetHistory` integer to reset just that pass. `r.NRD.Enable` is the master switch, and `r.NRD.ResetHistory` resets all passes.

Confidence and debug overrides are available for both reflection passes. Material classification and `ConfidenceMaterialThreshold` use the opaque GBuffer and are available under `r.NRD.RTR.*`. AO and MegaLights each have their own NRD histories and accept the filter controls. AO starts with a 12-pixel prepass and MegaLights diffuse starts with a 30-pixel prepass. Each pass accepts its own `PrepassRadius` override.

| Variable | Default | Effect |
| --- | --- | --- |
| `r.NRD.Enable` | `1` | Set `0` for native filtering on all supported signals or `1` for NRD. Re-enabling starts fresh NRD history. |
| `r.NRD.ResetHistory` | `0` | Change the integer to discard NRD history. Use `r.NRD.ResetHistory 1` for the first reset, `r.NRD.ResetHistory 2` for the next. |
| `r.NRD.MaxFrames` | `30` | RELAX specular history length in frames, from `0` to `255`. |
| `r.NRD.FastFrames` | `6` | Fast history length, from `0` to `MaxFrames`. |
| `r.NRD.HistoryFixFrames` | `3` | History reconstruction length, from `0` to `3`, constrained below `FastFrames`. |
| `r.NRD.HistoryFixStride` | `14` | History reconstruction stride, from `1` to `64` pixels. |
| `r.NRD.HistoryClampSigma` | `2` | Fast-to-main history clamp sigma, from `1` to `3`. |
| `r.NRD.PrepassRadius` | `50` | RELAX specular prepass radius in pixels, from `0` to `100`. |
| `r.NRD.AtrousIterations` | `5` | Spatial wavelet iterations, from `2` to `8`. |
| `r.NRD.PhiLuminance` | `1` | Specular luminance edge-stopping sensitivity, from `0.01` to `100`. |
| `r.NRD.LobeAngleFraction` | `0.5` | Normal rejection lobe fraction, from `0.001` to `1`. |
| `r.NRD.RoughnessFraction` | `0.15` | Roughness rejection fraction, from `0.001` to `1`. |
| `r.NRD.DepthThreshold` | `0.003` | Spatial depth rejection threshold, from `0.00001` to `1`. |
| `r.NRD.MinHitDistanceWeight` | `0.1` | Minimum ray-hit-distance weight, from `0.001` to `0.2`. |
| `r.NRD.VarianceBoost` | `0` | Extra specular variance on uncertain reprojection, from `0` to `10`. |
| `r.NRD.AntiFirefly` | `0` | Set `1` to enable RELAX firefly suppression or `0` to disable it. |
| `r.NRD.RoughnessEdgeStopping` | `1` | Enable roughness edge rejection with `1` or disable it with `0`. |
| `r.NRD.AntilagAcceleration` | `0.3` | History acceleration on clamping, from `0` to `1`. |
| `r.NRD.AntilagReset` | `0.5` | History reset strength, from `0` to `1`. |
| `r.NRD.AntilagSpatialSigma` | `4.5` | Spatial antilag sigma, from `0.01` to `100`. |
| `r.NRD.AntilagTemporalSigma` | `0.5` | Temporal antilag sigma, from `0.01` to `100`. |
| `r.NRD.DisocclusionThreshold` | `0.01` | Relative depth threshold for disocclusion, from `0.00001` to `1`. |
| `r.NRD.Confidence` | `1` | Enable generated specular history confidence with `1` or disable it with `0`. |
| `r.NRD.ConfidenceDepthThreshold` | `0.02` | Relative previous-depth tolerance, from `0.001` to `1`. |
| `r.NRD.ConfidenceNormalPower` | `8` | World-normal agreement exponent, from `0.1` to `64`. |
| `r.NRD.ConfidenceRoughnessThreshold` | `0.2` | Absolute roughness-change tolerance, from `0.001` to `1`. |
| `r.NRD.ConfidenceMaterialThreshold` | `0.25` | Metallic/specular change tolerance, from `0.001` to `1`. |
| `r.NRD.ConfidenceStrength` | `1` | Confidence modulation strength, from `0` to `1`. |
| `r.NRD.ConfidenceMin` | `0` | Confidence floor for valid continuing pixels, from `0` to `1`. |
| `r.NRD.MaterialIDs` | `1` | Enable NRD material classification and rejection with `1` or disable it with `0`. |
| `r.NRD.MaterialMetalThreshold` | `0.5` | Metallic classification threshold, from `0.01` to `0.99`. |
| `r.NRD.FirstPersonMaterialID` | `1` | Classify engine-tagged first-person surfaces when static lighting is disabled. |
| `r.NRD.MaterialStrandTweaks` | `0` | Enable NRD strand handling for foliage and hair with `1`. |
| `r.NRD.StrandThickness` | `0.001` | Thickness for strand handling, from `0.000001` to `0.1` metres. |
| `r.NRD.Debug` | `0` | Select a reflection contribution debug view, from `0` to `13`. |
| `r.NRD.DebugScale` | `100` | Depth/hit-distance display range in metres or motion amplification, from `0.001` to `100000`. |
| `r.NRD.DebugExposure` | `1` | Radiance and difference debug exposure, from `0.0001` to `10000`. |
| `r.NRD.DebugSplit` | `0.5` | Horizontal split position in mode `10`, from `0` to `1`. |
| `r.NRD.Translucency` | `1` | Set `0` to select native filtering for front-layer translucent reflections or `1` to use NRD when `r.NRD.Enable` is on. Re-enabling starts fresh history for that layer. |
| `r.NRD.AO` | `1` | Set `0` for native short-range AO or `1` to use NRD when `r.NRD.Enable` is on. Re-enabling starts fresh AO history. |
| `r.NRD.MegaLights` | `1` | Set `0` for native HWRT MegaLights filtering or `1` for NRD when `r.NRD.Enable` is on. Re-enabling starts fresh diffuse and specular histories. |

Enter a variable name by itself to query its value. Launch through `Launch-NRD.cmd` to load the bridge and make its console controls available.

### Per-pass blend weights

These five live CVars control how much NRD contributes to each pass. `0` uses Unreal's native result and skips NRD work for that pass. `1` uses the full NRD result and is the default. A fractional value blends the results before Unreal continues composition. The main `r.NRD.Enable` switch and the per-feature toggles still determine which passes can use NRD.

| CVar | Pass |
| --- | --- |
| `r.NRD.RTR.Weight` | Opaque Lumen reflections |
| `r.NRD.RTR.T.Weight` | Front-layer translucent Lumen reflections |
| `r.NRD.RTAO.Weight` | Lumen screen-space short-range AO |
| `r.NRD.MegaLights.Weight` | HWRT MegaLights diffuse |
| `r.NRD.MegaLights.Specular.Weight` | HWRT MegaLights specular |

For example, `r.NRD.RTAO.Weight 0.5` blends AO evenly. The legacy weights `r.NRD.Opaque.Weight`, `r.NRD.Translucency.Weight`, `r.NRD.AO.Weight` and `r.NRD.MegaLights.Diffuse.Weight` supply values when their corresponding overrides are `-1`. `r.NRD.MegaLights.Specular.Weight` is the existing direct control for that pass and defaults to `1`. Reflection debug views show the diagnostic signal at nonzero weights. Fractional blending requires typed UAV loads for the pass's output format. If a device lacks them, that pass uses native filtering at fractional weights and can still use NRD at `1`.

Debug mode `0` restores normal reflections. Modes `1`–`3` show raw radiance, denoised radiance and their absolute difference. Modes `4`–`9` show normals, roughness, view depth, hit distance, motion and input validity. Modes `10`–`13` show a raw/denoised split, NRD validation, history confidence and material IDs. Debug colors replace the reflection contribution, so their visibility depends on the surfaces and composition in the scene.

## Front-layer translucency

NRD processes reflected light from the nearest eligible translucent layer before Unreal composites it. The game must render Lumen's front-layer reflections, which is controlled by `r.Lumen.TranslucencyReflections.FrontLayer.Enable` and the game's reflection-quality preset. The bridge takes depth, packed normals and roughness from that layer, and trace distance from Lumen's resolve. It maintains independent NRD history with motion reconstructed from camera movement and that layer's depth. Moving translucent objects can still ghost because Unreal's front-layer pass supplies no per-object velocity. Material ID controls and material-based confidence use the opaque GBuffer only. [NVIDIA NRD guide](https://github.com/NVIDIA-RTX/NRD#overview)

## Short-range AO

NRD runs `RELAX_DIFFUSE` on the full-resolution screen-space short-range AO output before Lumen consumes it. The shader sends scalar visibility as grayscale diffuse radiance and uses scene depth, normals and motion. For bent-normal AO, it filters the vector length and reapplies the original direction. At effectively zero length it uses the surface normal for direction. AO has its own history, uses `r.NRD.MaxFrames` and `r.NRD.FastFrames` for the history limits, and uses a 12-pixel prepass. The native AO buffer provides averaged visibility without ray-hit distances. The integration supplies zero for that missing input. [NVIDIA NRD input documentation](https://github.com/NVIDIA-RTX/NRD)

This path runs when the game's `r.Lumen.ScreenProbeGather.ShortRangeAO` is enabled and its effective downsample factor is `1`. The packed bent-normal and scalar formats require typed UAV access on the D3D12 device. The separate hardware-ray-traced AO producer and downsampled AO retain their native path.

## MegaLights

The bridge filters opaque surface lighting when Unreal selects hardware ray tracing for MegaLights. It reads the two resolved lighting buffers before temporal accumulation and runs `RELAX_DIFFUSE` and `RELAX_SPECULAR` with independent histories. It substitutes the results and their luminance moments before the native spatial and compositing pass. Native temporal work still runs for fallback and companion outputs. The resolve has no per-pixel ray-hit-distance texture, so the NRD input uses zero for the missing distance. [NVIDIA NRD input documentation](https://github.com/NVIDIA-RTX/NRD)

`r.NRD.MegaLights` controls denoising when the renderer supplies hardware-traced MegaLights buffers. The stock build reports `r.MegaLights.EnableForProject=0`. The standalone launcher leaves the game's ray tracing and MegaLights settings in effect, so these two NRD passes are inactive on a stock setup. This NRD path covers full-size opaque GBuffer lighting. Hair and volumes have separate native passes.

## Build and test

`Build.cmd` uses Visual Studio 2022, DXC from Windows SDK 10.0.26100.0 or `SN2_NRD_DXC`, and the NRD and NRI dependencies from `E:\games\ark\game\Modding\ArkNRD`. Pass its root as the first argument if it moves. The build compiles the Subnautica 2 backend, shaders, and bridge and packages the required reference shaders, runtime libraries and licenses. Keep the `Build` files together.

The standalone launcher loaded the bridge and registered its console variables in an offscreen lobby on stock shaders. A second stock-shader run enabled Lumen reflections, front-layer translucency, and full-resolution short-range AO for the session and recorded NRD dispatches for all three passes.

The ARK GPU test passed on the Radeon RX 9060 XT. The first Subnautica 2 offscreen test logged at least 900 successful NRD command recordings with the D3D12 debug layer enabled. The adapted shader then passed GPU readback tests for the tonemapped second moment and the unresolved-pixel marker. In a copied save, the HWRT launcher recorded at least 600 NRD frames with the debug layer enabled and hardware ray tracing switched off and back on. The launcher restored its temporary files at exit. Visual quality and performance have yet to be evaluated.

The ARK control update was tested in the client lobby offscreen with the D3D12 debug layer. The game answered all 38 console queries and recorded a reflection dispatch in each of the 13 debug modes. It also accepted a fractional prepass radius, switched back to native filtering and then resumed NRD, and accepted live changes to the fast history, confidence and material settings. The debug views were verified for dispatch. Their visual appearance was not assessed in that run.

The translucent update passed GPU readback for a constant reflection on a valid translucent surface and for a pixel with no front-layer coverage. Offscreen lobby tests with the D3D12 debug layer recorded both layers at 1280×720 with Lumen HWRT enabled and disabled. The software-tracing test also toggled translucent NRD off and on and checked that it resumed with fresh history. Visual quality on moving translucent objects has yet to be evaluated.

The AO update recorded both scalar and bent-normal AO passes alongside opaque and translucent reflections at 1280×720 in the lobby with HWRT and the D3D12 debug layer enabled. Live AO toggling and history reset passed. A standalone GPU readback reduced alternating 0.3 and 0.7 visibility values to approximately 0.49 in both formats and preserved the bent-normal direction. In-game visual quality and performance have yet to be evaluated.

The MegaLights update recorded both opaque lighting streams in an offscreen HWRT lobby session with the D3D12 debug layer, including live toggling and a history reset. On a synthetic alternating 0.3/0.7 radiance input, GPU readback measured approximately 0.50/0.50 for diffuse and 0.46/0.53 for specular. This verifies filtering on the test signal. Gameplay image quality and performance have yet to be evaluated.

The weight update dispatched all five passes at distinct fractional weights in an offscreen HWRT lobby session with the D3D12 debug layer. MegaLights specular continued using its own weight while diffuse was set to zero. Reflection GPU readback measured 0.499 per channel for a half-weight blend of native 0.2 and NRD input 0.8.
