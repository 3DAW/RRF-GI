# RRF-GI

**Version 1.06** for **Unreal Engine 5.8** (Windows 64-bit, deferred renderer).

Radiance Response Field global illumination.

This is a **code-only** plugin. Enabling it does not add maps, meshes, or files under the project's `Content/` folder.

RRF-GI bakes a lighting-response volume on the GPU, stores that volume on the volume actor in the level, and evaluates it at runtime against GBuffer and scene lights. It does not use hardware RT cores, Lumen, neural networks, or per-pixel path tracing.

**Full documentation:** [Docs/UserGuide.md](Docs/UserGuide.md)

## Install

**Project plugin (source)**

1. Copy the folder that contains `RRFGI.uplugin` to `YourProject/Plugins/RRFGI/`.
2. Generate project files and compile with Unreal Engine **5.8**.
3. Enable **RRF-GI** in **Edit → Plugins** and restart if asked.

Unreal regenerates `Binaries/` and `Intermediate/` when you compile. Those folders are not part of the product.

**Fab**

Install from Fab, then enable **RRF-GI** in **Edit → Plugins**. No content is copied into `/Game/`.

## Workflow

1. Place an **RRFGI Volume** around the space that should receive GI. Scale it so it covers the room or building, not a small cube on the floor.
2. Select the volume and click **Capture Fallback Field**.
3. Wait until the viewport matches the captured look.
4. Click **Store GI** if capture did not already store (the log should mention a dense volume packed into the level actor).
5. **Save the level.** The bake lives on that actor inside the map. Packaged games load it from there; no recapture on startup.

Each volume has its own bake id. Two maps may both contain an actor named `RRFGIVolume`; they do not overwrite each other.

Ambient, contact, bounce mix, intensity, and filter strength can be tweaked live after the bake. Changing the mesh or sunlight layout requires a new capture.

## Project settings

**Edit → Project Settings → Plugins → RRF-GI**

- **Replace Lumen** (default on): RRF-GI owns indirect lighting for those views.
- **Denoise** presets: Fast Bilateral, Balanced A-trous, Quality NLM, Smooth Wavelet.
- **Visualize**: 0 lit, 1 GI only, 2 contact AO, 3 heatmap, 4 corners, 5 raw GI.

If Lumen is also disabled in the project (`r.Lumen.DiffuseIndirect.Allow=0`), interiors stay dark until a volume has a stored bake.

## Console variables

| CVar | Default | Meaning |
| --- | --- | --- |
| `r.RRFGI.Enable` | 1 | Master switch |
| `r.RRFGI.Intensity` | 1 | Indirect scale |
| `r.RRFGI.ReplaceLumen` | 1 | Disable Lumen GI/reflections on RRF-GI views |
| `r.RRFGI.Denoise` | 1 | Runtime GI denoise |
| `r.RRFGI.Visualize` | 0 | 0=lit, 1=GI only, 2=AO, 3=heatmap, 4=corners, 5=raw GI |

## Requirements

- Unreal Engine 5.8
- Windows 64-bit
- Deferred renderer (GBuffer)
- Shader Model 5 compute

## License

Copyright 2026 3DAW. All Rights Reserved. Distributed on Fab under the Fab / Unreal Engine Marketplace EULA.

## Version 1.06

- Multiple parent volumes and detail volumes combine (finer bake replaces coarser inside its box). **Volume Mix** on the parent: Combine (default) or Average.
- **Bake Source → Lumen Snapshot** freezes Lumen-lit SceneColor into the volume.
- Detail volumes bake denser than the parent and overlay full GI, not occupancy-only blotches.
- Editor viewport HUD: Lumen online/offline and which volume the camera is inside.
- Voxel Grid slider goes to 4096; capture still stores at most 256³. **Baked Grid** shows what was actually captured.
- Duplicate volumes get a new bake id so they do not share or wipe the original store.

## Version 1.05

- Lowest scalability keeps sky lighting and screen-space light shadows, so interiors stay shaded instead of a flat GI pass.
