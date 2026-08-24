# RRF-GI Quick Start

**Version 1.06** — Radiance Response Field Global Illumination for Unreal Engine 5.8, deferred renderer, Windows 64-bit.

For the full feature list, project settings, bake options, packaging, and troubleshooting, see [UserGuide.md](UserGuide.md).

---

## Requirements

| Item | Minimum |
|---|---|
| Unreal Engine | 5.8 |
| Platform | Windows 64-bit |
| Renderer | Deferred (GBuffer) |
| Shader Model | SM5 / compute |
| Hardware RT | Not required |

---

## Installation

### From Fab

1. Purchase and install the plugin from Fab.
2. Open your project in UE 5.8.
3. Go to **Edit → Plugins**, search for **RRF-GI**, enable it, and restart the editor.

### From ZIP / source

1. Extract so that `RRFGI.uplugin` is at `YourProject/Plugins/RRFGI/RRFGI.uplugin`.
2. Right-click the `.uproject` → **Generate Visual Studio project files**.
3. Build in Development Editor configuration.
4. Enable **RRF-GI** in **Edit → Plugins** and restart.

---

## First bake (5 steps)

1. **Place an RRFGI Volume** into the level (search *RRFGI Volume* in Place Actors).  
   Scale it to fully enclose the indoor space you want lit — do not leave it as a tiny default cube.

2. **Select the volume** in the viewport or World Outliner.

3. In the **Details** panel, under **RRF-GI**, set **Bake Source** to **GPU** or **Lumen Snapshot**, then click **Capture Fallback Field**.

4. Wait for the progress notification in the bottom-right corner.  
   The viewport will update with indirect lighting while the bake runs.

5. Click **Store GI** (same Details panel section).  
   This serialises the volume into the level actor. **Save the level (`Ctrl+S`).**  
   The bake is now embedded in the map — packaged games load it without re-baking.

Optional helpers (Place Actors): **RRFGI Detail Volume** (denser overlay — recapture it after the parent), **RRFGI Block Volume** (dims GI; Amount / Fade compose the hole), **RRFGI Beacon Volume** (box emitter). You can place more than one parent **RRFGI Volume**. They combine: the denser bake wins inside its box. **Volume Mix** on the parent (Combine / Average) controls that.

---

## Post-bake adjustments (no re-bake needed)

All sliders take effect immediately in the viewport:

| Control | Effect |
|---|---|
| Ambient | Lift the dark base of the indirect signal |
| Contact | Screen-space contact shadow blend |
| Bounce Mix | Blend between 0-bounce and full-bounce GI |
| Intensity Scale | Overall indirect brightness multiplier |
| Filter Strength | Bilateral denoise radius |
| Shadow Mode | Realtime = screen-space every frame. Cached = occupancy from last capture (no camera-edge artifacts). Recapture when lights move. |
| VR Thicker Screen Shadows | On in VR: thicker screen-space shadows. Uncheck on the volume for desktop-thin rays |

---

## Project Settings

**Edit → Project Settings → Plugins → RRF-GI**

| Setting | Default | Notes |
|---|---|---|
| Replace Lumen | On | RRF-GI overrides Lumen indirect for views that have a volume. Turn off to blend both. |
| Denoise Preset | Balanced A-trous | Fast Bilateral (cheapest) → Balanced → Quality NLM → Smooth Wavelet (highest quality) |
| Visualize Mode | 0 (lit) | See *Visualize* below |

---

## Console variables

```
r.RRFGI.Enable        1    Master switch (0 = off)
r.RRFGI.Intensity     1.0  Global indirect scale
r.RRFGI.ReplaceLumen  1    Disable Lumen GI on RRF-GI views
r.RRFGI.Denoise       1    Runtime GI denoising
r.RRFGI.Visualize     0    0=lit  1=GI only  2=contact AO  3=heatmap  4=corners  5=raw GI
```

---

## Multiple volumes / multiple maps

- Each volume stores its own bake keyed by `BakeId` (a GUID assigned at first bake).
- Two maps can each contain a volume named `RRFGIVolume`; they do not overwrite each other.
- Volumes in the same map stack additively; place non-overlapping volumes for best results.

---

## Troubleshooting

| Symptom | Likely cause | Fix |
|---|---|---|
| Interior stays dark after bake | Lumen is also disabled but RRF-GI not yet stored | Click **Store GI**, save the level |
| Bake runs but viewport doesn't update | Shader compilation still in progress | Wait for the shader compiler to finish (bottom-right indicator) |
| Plugin won't enable | Engine version mismatch | Confirm your project targets UE 5.8 |
| Compile error on project open | Missing build tools | Install Visual Studio 2022 with the **Game development with C++** workload |

---

## Support

- Issues: https://github.com/3DAW/RRF-GI/issues
- Documentation: https://github.com/3DAW/RRF-GI
