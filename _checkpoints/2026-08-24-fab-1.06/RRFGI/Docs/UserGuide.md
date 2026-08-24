# RRF-GI User Guide

**Version 1.06** — Radiance Response Field global illumination for **Unreal Engine 5.8** (Windows 64-bit, deferred renderer).

This guide explains what the plugin adds, how it works, and how to install, bake, and ship it in a project.

---

## 1. What this product is

RRF-GI is a **code-only** plugin. Enabling it does not copy maps, meshes, materials, or other assets into `/Game/`.

It adds baked, GPU-evaluated **indirect lighting** that does **not** require:

- hardware ray-tracing cores
- Lumen
- neural networks
- per-pixel path tracing at runtime

Typical use: interiors and authored spaces where you want stable bounced light that survives editor restarts and packaged builds.

---

## 2. Features added by the plugin

| Feature | What it does |
|---|---|
| **RRFGI Volume actor** | Placeable volume that owns one GI field. |
| **GPU bake** | Occupancy-based Monte Carlo capture on the GPU. |
| **Lumen Snapshot** | Freeze Lumen-lit SceneColor into the volume (static GI). |
| **Multi-volume combine** | Several parent volumes and detail volumes stack; finer cells replace coarser ones. |
| **Store GI** | Serializes the dense bake into the volume actor in the level. Packaged games load it from there. |
| **Runtime evaluate** | Reconstructs indirect light from the stored field, current GBuffer, and scene lights. |
| **Albedo composite** | Mixes GI with scene color while keeping material texture color. |
| **Contact AO** | Screen-space crease / contact shadows on direct lighting. Live, no recapture. |
| **Ambient / HDRI fill** | Lifts dark walls with color or an equirectangular HDRI. Live, no recapture. |
| **Bounce mix** | Separate 1st / 2nd / 3rd bounce weights plus preserve-direct. Live, no recapture. |
| **Denoise presets** | Fast Bilateral, Balanced A-trous, Quality NLM, Smooth Wavelet. |
| **Temporal reconstruction** | History blend to stabilize the evaluated GI. |
| **Optional screen-space GI** | Extra nearby bounce from visible surfaces. Off by default. |
| **Replace Lumen** | Lets RRF-GI own indirect lighting on views that have a volume. |
| **Visualize modes** | Lit, GI only, contact AO, heatmap, corners, raw GI. |

---

## 3. How it works

1. You place an **RRFGI Volume** around a space and capture a **Radiance Response Field**.
2. The bake stores a 3D lighting-response volume (irradiance + visibility) on that actor.
3. At runtime the plugin injects a deferred pass after GBuffer:
   - evaluate the field against current lights
   - optional contact AO
   - denoise
   - temporal history
   - composite onto scene color using albedo
4. **Store GI** writes the bake into the map. Saving the level is what persists it. The game does not recapture on startup.

Each volume has a private `BakeId`. Two maps can both contain an actor named `RRFGIVolume` without overwriting each other.

---

## 4. Requirements

| Item | Requirement |
|---|---|
| Unreal Engine | **5.8** |
| Platform | Windows 64-bit |
| Renderer | Deferred (GBuffer) |
| Shader model | SM5 compute |
| Hardware RT | Not required |
| Visual Studio | 2022 with **Game development with C++** (for compiling the plugin from source) |

This plugin is for Win64 only (`PlatformAllowList: Win64` in `RRFGI.uplugin`).

---

## 5. Installation

### From Fab

1. Install the product from Fab into Unreal Engine **5.8**.
2. Open your project.
3. **Edit → Plugins**, search **RRF-GI**, enable it, restart if asked.

### From ZIP (source)

The submitted package is source-only. Unreal regenerates `Binaries/` and `Intermediate/` when you compile.

1. Unzip so the plugin folder is:

   `YourProject/Plugins/RRFGI/RRFGI.uplugin`

2. Right-click the `.uproject` → **Generate Visual Studio project files**.
3. Open the solution and build **Development Editor | Win64**.
4. Enable **RRF-GI** in **Edit → Plugins** and restart.

The plugin does not add content under `/Game/`.

---

## 6. Implement in a project

### 6.1 Project lighting setup

1. Use the **deferred** renderer (default for a standard UE game project).
2. Place a **Directional Light** (sun) and, if you want sky fill, a **Sky Light**.
3. Optional: set `r.Lumen.DiffuseIndirect.Allow=0` if you want Lumen off globally. If you do that, interiors stay dark until an RRF-GI volume has a **stored** bake.

Recommended first setup:

- **Edit → Project Settings → Plugins → RRF-GI**
- **Replace Lumen** = on
- **Override Sky Light** = on
- **Denoise Preset** = Balanced A-trous
- **Visualize** = 0 (lit)

### 6.2 Place a volume

1. In **Place Actors**, search **RRFGI Volume**.
2. Drop it in the level.
3. Scale / move the brush so it fully encloses the interior (room, apartment, building). Do not leave the default tiny cube.

Place one volume per authored space, or several overlapping volumes — they **combine**. The denser bake replaces the coarser one inside its box. Set **Volume Mix** to **Combine** (default) or **Average**.

The bake grid is always a cube of voxels fitted to the brush. A slab such as 2400×2400×1200 used to stretch those voxels in XY and look blocky compared to a 1200 cube. Capture now keeps the short-axis cell size, so that slab at Resolution 64 uses 128³ instead of 64³.

### 6.3 First bake

1. Select the volume.
2. In **Details → RRF-GI → Bake**:
   - **Bake Source** = GPU, or **Lumen Snapshot** to freeze Lumen into the volume
   - **Quality** = Balanced (16 rays) for GPU
   - **Voxel Grid** = 256 is the default (the slider goes to 4096; capture stores at most 256³ — see **Baked Grid**)
3. Click **Capture Fallback Field**.
4. Wait for the editor notification and shader compile to finish.
5. Click **Store GI**.
6. Save the level (`Ctrl+S`).

The **Saved File Size** field should change from `Not stored` to a byte count. That means the bake is inside the map.

### 6.4 Live look (no recapture)

These take effect immediately in the viewport:

| Control | Use |
|---|---|
| **Intensity Scale** | Overall GI brightness |
| **Filter Strength** | 0 = sharp voxels, 1 = smooth |
| **Ambient** | HDRI / color fill on dark surfaces |
| **Contact** | Crease AO on fridge bases, cabinet corners, etc. |
| **Bounces** | 1st / 2nd / 3rd bounce mix and preserve-direct |
| **Blend** | Albedo (keep texture color), Overlay, Soft Light, Multiply |
| **Shadow Mode** | Realtime (screen-space rays every frame) or Cached (occupancy from last capture, no camera-edge artifacts). Recapture when lights move. |
| **Screen Shadow Strength / Distance** | Lowest + Realtime mode: depth-buffer shadows from scene lights |
| **VR Thicker Screen Shadows** | On (default): thicker screen-space rays in VR/stereo so both eyes match. Uncheck to use the same thin rays as desktop |

Recapture only when geometry or the sun / light layout changes.

### 6.5 Detail, block, and beacon volumes

These helpers refine one parent **RRFGI Volume**. They do not replace it and they do not steal the camera.

| Actor | Use |
|---|---|
| **RRFGI Detail Volume** | Denser bake that overlays the parent GI inside its box (finer cells win). Recapture the detail actor after the parent. Status shows whether it has a bake. |
| **RRFGI Block Volume** | Dims evaluated GI inside the box. **Amount** (0–1) and **Fade (cm)** control the hole. Ambient fill still applies. Leave **Cut Bake** off if you want bounce to travel through; turn it on only to exclude that space from the bake. |
| **RRFGI Beacon Volume** | Box emitter. Color / intensity update live. Recapture the parent so bounce from the beacon is stored in the field. |

Caps: 4 detail volumes, 8 block volumes, beacons share the existing 16 light slots (preferred so a dim fill light does not drop them). Disable with **bEnabled** and recapture.

---

## 7. Bake settings (recapture required)

| Setting | Meaning |
|---|---|
| Resolution | Grid size per axis. Large worlds cap automatically. 512 is for small interiors only. |
| Quality | Fast 8 / Balanced 16 / Quality 32 / Ultra 48 rays |
| Monte Carlo Samples | 0 = use Quality. 8–64 overrides ray count |
| Occlusion Ray Length | Hemisphere / AO ray length in cm |
| AO Contrast | 1 = linear, 1.5–2 = stronger corners |
| Monte Carlo | Enable stochastic sampling |
| Soft Area Shadows | Extra jittered rays for rect / area lights |
| Bake Light Shadows | Occupancy traces toward lights. Stores a soft shadow mask for floors/walls even when Unreal shadow maps are off. Recapture required. |
| Shadow Softness (cm) | Penumbra radius of those baked shadows. Larger = blurrier. |
| Surface Voxels Only | Skip empty air / solids; bake near geometry |
| Surface Shell (cm) | How far from geometry a voxel is still baked |
| AO Falloff | How fast baked AO fades away from surfaces |
| Include Sky | Bake sky contribution |
| Include Emissive | Bake emissive surfaces |

---

## 8. Project Settings reference

**Edit → Project Settings → Plugins → RRF-GI**

### Global

| Setting | Default | Meaning |
|---|---|---|
| Enable | On | Master switch |
| Intensity | 1 | Global indirect scale |
| Replace Lumen | On | Disable Lumen GI/reflections on RRF-GI views |
| Override Sky Light | On | RRF-GI consumes SkyLight; engine IBL is disabled |
| Visualize | 0 | See section 10 |

### Runtime

| Setting | Default | Meaning |
|---|---|---|
| Contact Correction | On | Screen-space contact AO |
| Temporal Reconstruction | On | History blend |
| Temporal Alpha | 0.12 | Lower = more history, stabler, more ghosting |
| Max Dynamic Lights | 16 | Lights projected into the field |
| Screen Space GI | Off | Extra nearby bounce from the GBuffer |
| Use Sky Light | On | Include SkyLight in evaluation |
| Allow Unbaked Fallback | On | Still evaluate if a volume has no stored bake |

### Denoise

Pick a **Try:** preset first. Switch to **Custom** only if you need to tune method, iterations, spatial/range sigma, NLM radii, or wavelet threshold.

---

## 9. Console variables

| CVar | Default | Meaning |
|---|---|---|
| `r.RRFGI.Enable` | 1 | Master switch |
| `r.RRFGI.Intensity` | 1 | Indirect scale |
| `r.RRFGI.ReplaceLumen` | 1 | Disable Lumen on RRF-GI views |
| `r.RRFGI.OverrideSkyLight` | 1 | Disable engine sky lighting / IBL |
| `r.RRFGI.Denoise` | 1 | Runtime denoise |
| `r.RRFGI.Filter` | -1 | 0–1 cleanup. -1 uses the volume Filter Strength |
| `r.RRFGI.SSGI` | 0 | Mix screen-space GI |
| `r.RRFGI.Visualize` | 0 | Debug view |

Console command:

```
r.RRFGI.Capture
```

Captures every RRF-GI volume in editor, PIE, or game worlds.

---

## 10. Visualize modes

`r.RRFGI.Visualize` or Project Settings → Visualize:

| Value | View |
|---|---|
| 0 | Lit (final composite) |
| 1 | GI only |
| 2 | Contact AO |
| 3 | Heatmap |
| 4 | Corners / edges |
| 5 | Raw GI (before denoise) |

A green square in the corner means the pass ran and a volume is present.

Volume **Preview** (editor only): enable **Show Bake Preview** and pick Irradiance / Ambient Occlusion / Heatmap / Corners to draw sampled voxels.

---

## 11. Packaging a game

1. Bake and **Store GI** for every volume.
2. Save each map.
3. Package as usual. The bake lives on the volume actor inside the level; the game does not recapture on startup.
4. Win64 Development and Shipping are supported. The plugin is a Runtime module.

If a packaged build has no GI, the usual cause is that **Store GI** was never clicked, or the map was not saved after store.

---

## 12. Troubleshooting

| Symptom | Cause | Fix |
|---|---|---|
| Interior stays dark | No stored bake, or Lumen also off | Capture → Store GI → save the level |
| Viewport does not update after bake | Shaders still compiling | Wait for the shader compile indicator |
| Plugin will not enable | Engine mismatch | Use Unreal Engine **5.8** |
| Compile error on project open | Missing C++ tools | Install VS 2022 Game development with C++ |
| GI looks like occupancy cubes | Volume too large for the chosen resolution | Lower resolution is auto-capped; recapture; raise Filter Strength |
| Moving camera ghosts | SSGI or high temporal history | Keep `r.RRFGI.SSGI 0`; raise Temporal Alpha |
| Two maps overwrite each other | They should not | Each volume has its own BakeId; save both maps after Store GI |
| Plugin folder is huge | Binaries / Intermediate included | Do not ship those folders; Unreal regenerates them on compile |

---

## 13. Support

- Issues: https://github.com/3DAW/RRF-GI/issues
- This guide: `Docs/UserGuide.md`
- Short setup: `Docs/QuickStart.md`

---

## 14. Version 1.06

- Multiple parent volumes and detail volumes combine. **Volume Mix**: Combine (finer replaces coarser) or Average.
- **Bake Source → Lumen Snapshot** freezes Lumen-lit SceneColor into the volume.
- Detail volumes bake denser than the parent and overlay full GI.
- Editor HUD shows Lumen online/offline and the Outliner name of the volume the camera is inside (`r.RRFGI.EditorHud 0` hides it).
- Voxel Grid slider to 4096; dense store max remains 256³. **Baked Grid** shows the captured size.
- Duplicating a volume assigns a new bake id so the original store is not shared or wiped.
