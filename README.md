# RRF-GI

Radiance Response Field global illumination for **Unreal Engine 5.6**.

RRF-GI evaluates precomputed local lighting responses at runtime. It does not use neural networks, photon tracing, or per-pixel path bouncing. Current lights are projected into a 16-direction basis and combined with a volume of stored responses, then refined with screen-space contact occlusion and temporal reconstruction.

This plugin is a first Unreal implementation of the RRF-GI design discussed in [this Perplexity session](https://www.perplexity.ai/search/a8eed651-4a33-4b1b-9244-3b15f72f5982).

## What it is

Runtime lighting is a lookup, not a transport solve:

```
Offline / capture:
  Geometry + materials → lighting-response field

Runtime:
  Current lights + camera + local surface data
                      ↓
               GI reconstruction
```

Each cell stores a compressed response to light from 16 spherical-Fibonacci directions. A dynamic light becomes a set of basis coefficients `c_k`. Indirect irradiance is:

```
L_indirect ≈ Σ c_k · R_k(x, n)
```

That is the core of **Radiance Response Field GI**: expensive multi-bounce behaviour is encoded in the field; runtime work is interpolation, small vector math, contact correction, and temporal blend.

## Pipeline

```
GBuffer
  → light-to-basis projection
  → response-field evaluation
  → screen-space contact correction
  → temporal reconstruction (depth/velocity reject + neighborhood clamp)
  → composite onto scene color (indirect * albedo)
```

Optional later stages from the original design, not in this first drop:

- Surface-cluster bake instead of a uniform volume
- Portal / door response states
- High-end ray-query correction only where the field is uncertain
- Event-driven invalidation for destroyed geometry

## Install

1. Copy this repository into your project's `Plugins/RRFGI` folder (the folder that contains `RRFGI.uplugin`).
2. Generate project files and compile with Unreal Engine **5.6**.
3. Enable **RRF-GI** in **Edit → Plugins**.
4. Place an **RRFGI Volume** around the space you want lit.
5. Click **Capture Fallback Field** on the volume (also runs on BeginPlay if empty).

Keep Lumen enabled if you want. This prototype composites extra indirect lighting after the GBuffer; it does not replace Lumen.

## Console variables

| CVar | Default | Meaning |
| --- | --- | --- |
| `r.RRFGI.Enable` | 1 | Master switch |
| `r.RRFGI.Intensity` | 1 | Indirect scale |

Project settings: **Edit → Project Settings → Plugins → RRF-GI**.

## Current scope

Implemented:

- UE 5.6 plugin modules (`RRFGI`, `RRFGIShaders`)
- `ARRFGIVolume` + GPU 3D response / visibility volumes
- 16-lobe lighting basis from directional, sky, and local lights
- RDG compute passes: evaluate, contact, temporal
- Scene-color composite
- Unbaked fallback capture so the plugin lights a level before a full offline bake exists

Not implemented yet:

- Offline high-quality response bake (path-traced or rasterized form factors)
- Surface-cluster graph and portal states
- Dedicated specular / glossy path
- Hardware RT correction layer

## Design notes

RRF-GI is aimed at authored levels where geometry is mostly static and lighting changes inside known limits. It should scale to hardware without DXR. Dynamic characters should sample the field and add local contact lighting rather than rebuilding the world.

It will not match offline path tracing for mirrors, tiny occluders, or arbitrary destruction. Those cases need local visibility fallbacks, which are the next implementation step.

## Requirements

- Unreal Engine 5.6
- Windows 64-bit
- Deferred renderer (GBuffer)
