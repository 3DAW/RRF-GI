# RRF-GI

Radiance Response Field global illumination for **Unreal Engine 5.6** (Windows 64-bit, deferred renderer).

This is a **code-only** plugin. Enabling it does not add maps, meshes, or files under your project's `Content/` folder. Demo levels are distributed as a **separate example project**.

RRF-GI evaluates a baked lighting-response volume at runtime. It does not use hardware RT cores, Lumen, neural networks, or per-pixel path tracing. Capture stores surface voxels; Store GI writes a compact blob with the level.

## Install

**Project plugin**

1. Copy the folder that contains `RRFGI.uplugin` to `YourProject/Plugins/RRF-GI/`.
2. Generate project files and compile with Unreal Engine **5.6**.
3. Enable **RRF-GI** in **Edit → Plugins** and restart if asked.

**Fab / engine plugin**

Install from Fab, then enable **RRF-GI** in **Edit → Plugins**. No content is copied into `/Game/`.

## Use

1. Place an **RRFGI Volume** around the space.
2. Click **Capture Fallback Field** (GPU bake).
3. Click **Store GI** to keep the bake in the level (compact blob, not a new Content asset).
4. Optional: **Ambient** (HDRI / color fill), **Denoise** presets in **Project Settings → Plugins → RRF-GI**.

This plugin can replace Lumen GI for the view (`r.RRFGI.ReplaceLumen`, default on). SM5 compute only.

## Console variables

| CVar | Default | Meaning |
| --- | --- | --- |
| `r.RRFGI.Enable` | 1 | Master switch |
| `r.RRFGI.Intensity` | 1 | Indirect scale |
| `r.RRFGI.ReplaceLumen` | 1 | Disable Lumen GI/reflections on RRF-GI views |
| `r.RRFGI.Denoise` | 1 | Runtime GI denoise master switch |
| `r.RRFGI.Visualize` | 0 | 0=lit, 1=GI only, 2=AO, 3=heatmap, 4=corners, 5=raw GI |

## Example project

Not included in this plugin. Download the separate example zip and unzip it **outside** your game project. That sample `.uproject` enables RRF-GI; it must not be copied into another project's `Content/` folder.

## Requirements

- Unreal Engine 5.6
- Windows 64-bit
- Deferred renderer (GBuffer)

## License

Copyright 2026 3DAW. All Rights Reserved. See `LICENSE`.
