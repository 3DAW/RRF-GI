// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Engine/Texture2D.h"
#include "UObject/SoftObjectPath.h"
#include "RRFGITypes.generated.h"

/** Number of lighting-response basis directions stored per cell. */
#ifndef RRFGI_BASIS_COUNT
#define RRFGI_BASIS_COUNT 16
#endif

UENUM(BlueprintType)
enum class ERRFGIMaterialClass : uint8
{
	Diffuse = 0,
	RoughGlossy = 1,
	SmoothGlossy = 2,
	Translucent = 3,
	Emissive = 4
};

/**
 * Compressed per-cell lighting response from the Radiance Response Field design.
 * Runtime lighting is a linear combination of these coefficients against the
 * current light-state basis. No photons or path bounces at runtime.
 */
USTRUCT(BlueprintType)
struct RRFGI_API FRRFGIRadianceResponse
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	FVector Position = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	FVector Normal = FVector::UpVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	FLinearColor Albedo = FLinearColor::White;

	/** Response to each lighting basis direction (RGB packed per coefficient). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	TArray<FLinearColor> ResponseCoefficients;

	/** Per-basis visibility confidence in [0, 1]. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	TArray<float> VisibilityData;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	ERRFGIMaterialClass MaterialClass = ERRFGIMaterialClass::Diffuse;

	FRRFGIRadianceResponse()
	{
		ResponseCoefficients.Init(FLinearColor::Black, RRFGI_BASIS_COUNT);
		VisibilityData.Init(1.0f, RRFGI_BASIS_COUNT);
	}
};

/** GPU-friendly packed cell (64 bytes). */
struct FRRFGIPackedCell
{
	FVector3f Position;
	float Validity;
	FVector3f Normal;
	uint32 MaterialClass;
	FVector3f Albedo;
	float Pad0;
};

/** Runtime light projected into the 16-direction lighting basis. */
struct FRRFGILightBasis
{
	FVector4f Coefficients[RRFGI_BASIS_COUNT];
	FVector3f DominantDirection;
	float Intensity;
};

UENUM(BlueprintType)
enum class ERRFGIBakeDevice : uint8
{
	CPU UMETA(Hidden),
	GPU UMETA(DisplayName = "GPU")
};

UENUM(BlueprintType)
enum class ERRFGIBakeSource : uint8
{
	GPU UMETA(DisplayName = "GPU (plugin GI)"),
	LumenSnapshot UMETA(DisplayName = "Lumen Snapshot (static)")
};

UENUM(BlueprintType)
enum class ERRFGIBakeQuality : uint8
{
	Fast UMETA(DisplayName = "Fast (16 rays)"),
	Balanced UMETA(DisplayName = "Balanced (16 rays)"),
	Quality UMETA(DisplayName = "Quality (32 rays)"),
	Ultra UMETA(DisplayName = "Ultra (48 rays)")
};

UENUM(BlueprintType)
enum class ERRFGIDenoiseMethod : uint8
{
	ATrous UMETA(DisplayName = "A-trous wavelet"),
	Bilateral UMETA(DisplayName = "Bilateral"),
	NonLocalMeans UMETA(DisplayName = "Non-Local Means"),
	Wavelet UMETA(DisplayName = "Wavelet / ATWT")
};

UENUM(BlueprintType)
enum class ERRFGIDenoisePreset : uint8
{
	Off UMETA(DisplayName = "Off"),
	FastBilateral UMETA(DisplayName = "Try: Fast Bilateral"),
	BalancedATrous UMETA(DisplayName = "Try: Balanced A-trous"),
	QualityNLM UMETA(DisplayName = "Try: Quality NLM"),
	SmoothWavelet UMETA(DisplayName = "Try: Smooth Wavelet"),
	Custom UMETA(DisplayName = "Custom")
};

#ifndef RRFGI_UI_MAX_RESOLUTION
#define RRFGI_UI_MAX_RESOLUTION 4096
#endif
#ifndef RRFGI_MAX_BAKE_RESOLUTION
#define RRFGI_MAX_BAKE_RESOLUTION RRFGI_UI_MAX_RESOLUTION
#endif
#ifndef RRFGI_MAX_GPU_VOLUME_DIM
#define RRFGI_MAX_GPU_VOLUME_DIM 160
#endif
#ifndef RRFGI_MAX_SNAPSHOT_DIM
#define RRFGI_MAX_SNAPSHOT_DIM 256
#endif
#ifndef RRFGI_MAX_OCCUPANCY_DIM
#define RRFGI_MAX_OCCUPANCY_DIM 256
#endif
#ifndef RRFGI_MAX_DETAIL_VOLUMES
#define RRFGI_MAX_DETAIL_VOLUMES 8
#endif
#ifndef RRFGI_MAX_BLOCK_VOLUMES
#define RRFGI_MAX_BLOCK_VOLUMES 8
#endif
#ifndef RRFGI_REGION_FADE_CM
#define RRFGI_REGION_FADE_CM 200.0f
#endif

inline int32 RRFGIRequestedBakeDim(int32 Resolution)
{
	return FMath::Clamp(Resolution, 8, RRFGI_MAX_BAKE_RESOLUTION);
}

inline FString RRFGIBakedGridLabel(int32 Requested, int32 Actual)
{
	if (Actual <= 0)
	{
		return TEXT("—");
	}
	if (Requested != Actual)
	{
		return FString::Printf(TEXT("%d³ (requested %d)"), Actual, Requested);
	}
	return FString::Printf(TEXT("%d³"), Actual);
}

inline int32 RRFGIGpuVolumeDim(int32 Resolution)
{
	return FMath::Clamp(Resolution, 8, RRFGI_MAX_GPU_VOLUME_DIM);
}

/** Large worlds keep ~20–25 cm cells so GI interpolates instead of painting occupancy cubes. */
inline int32 RRFGIGpuVolumeDimForWorld(int32 Resolution, float VolumeMaxCm)
{
	const int32 Requested = RRFGIGpuVolumeDim(Resolution);
	int32 Cap = RRFGI_MAX_GPU_VOLUME_DIM;
	if (VolumeMaxCm > 2000.0f)
	{
		Cap = 96;
	}
	else if (VolumeMaxCm > 1200.0f)
	{
		Cap = 128;
	}
	return FMath::Min(Requested, Cap);
}

/** The GPU field is always Dim^3, mapped onto the brush AABB. Large rooms cap so capture stays interactive. */
inline int32 RRFGIGpuVolumeDimForWorldBox(int32 Resolution, const FVector& VolumeSize)
{
	const float MaxCm = FMath::Max3(
		FMath::Abs(static_cast<float>(VolumeSize.X)),
		FMath::Abs(static_cast<float>(VolumeSize.Y)),
		FMath::Abs(static_cast<float>(VolumeSize.Z)));
	return RRFGIGpuVolumeDimForWorld(RRFGIGpuVolumeDim(Resolution), MaxCm);
}

UENUM(BlueprintType)
enum class ERRFGIPreviewMode : uint8
{
	Irradiance UMETA(DisplayName = "Irradiance"),
	AmbientOcclusion UMETA(DisplayName = "Ambient Occlusion"),
	Heatmap UMETA(DisplayName = "Heatmap"),
	Corners UMETA(DisplayName = "Corners / Edges")
};

UENUM(BlueprintType)
enum class ERRFGIPreviewClass : uint8
{
	Empty = 0,
	Wall = 1,
	Edge = 2,
	Corner = 3
};

USTRUCT(BlueprintType)
struct RRFGI_API FRRFGIPreviewSettings
{
	GENERATED_BODY()

	/** 0 = hide empty air, 1 = show every empty cell. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Preview", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float EmptyDensity = 0.0f;

	/** Fraction of flat-wall voxels to draw. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Preview", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float WallDensity = 0.18f;

	/** Fraction of edge voxels to draw. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Preview", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float EdgeDensity = 0.65f;

	/** Fraction of corner voxels to draw. 1 = every corner. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Preview", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float CornerDensity = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Preview", meta = (ClampMin = "1000", ClampMax = "80000"))
	int32 MaxPoints = 22000;
};

USTRUCT(BlueprintType)
struct RRFGI_API FRRFGIAmbientSettings
{
	GENERATED_BODY()

	/** Adds HDRI / tinted ambient into dark surfaces. Live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Ambient")
	bool bEnable = true;

	/** Equirectangular (lat-long) HDRI. Leave empty to use Color only. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Ambient")
	TObjectPtr<UTexture2D> HDRI;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Ambient", meta = (ClampMin = "0.0", ClampMax = "8.0"))
	float Intensity = 0.35f;

	/** Multiply / white-balance the ambient. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Ambient")
	FLinearColor Color = FLinearColor(0.85f, 0.9f, 1.0f);

	/** EV stop. +1 doubles brightness. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Ambient", meta = (ClampMin = "-6.0", ClampMax = "6.0"))
	float Exposure = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Ambient", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float Contrast = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Ambient", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float Saturation = 1.0f;

	/** Rotate the HDRI around world Z, in degrees. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Ambient", meta = (ClampMin = "0.0", ClampMax = "360.0"))
	float Rotation = 0.0f;

	/** 0 = add ambient everywhere, 1 = only lift dark / shadowed walls. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Ambient", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float ShadowFill = 0.8f;
};

UENUM(BlueprintType)
enum class ERRFGIShadowMode : uint8
{
	/** Per-view depth march every frame. Sharp furniture contact, but can ring and show the frame edge up close. Cheap (~0.3–1 ms). */
	RealtimeScreenSpace UMETA(DisplayName = "Realtime (Screen Space)"),
	/** Occupancy shadows from the last capture. No screen-space rays, no swimming. Recapture when lights move. */
	CachedWorldSpace UMETA(DisplayName = "Cached (Update On Light Move)")
};

USTRUCT(BlueprintType)
struct RRFGI_API FRRFGIContactSettings
{
	GENERATED_BODY()

	/** Screen-space contact AO in creases (fridge/stove bases, cabinet corners). Live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Contact")
	bool bEnable = true;

	/** How hard contact darkens direct lighting. 0 = off. Live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Contact", meta = (DisplayName = "Strength", ClampMin = "0.0", ClampMax = "1.0", UIMin = "0.0", UIMax = "1.0"))
	float Strength = 0.45f;

	/** How far contact shadows reach, in centimeters. Live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Contact", meta = (DisplayName = "Radius (cm)", ClampMin = "8.0", ClampMax = "250.0", UIMin = "8.0", UIMax = "250.0"))
	float RadiusCm = 90.0f;

	/** How fast the shadow fades with distance. 0.5 = long and soft, 2 = tight. Live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Contact", meta = (DisplayName = "Falloff", ClampMin = "0.25", ClampMax = "4.0", UIMin = "0.25", UIMax = "4.0"))
	float Falloff = 2.0f;

	/** Contrast of the crease. Higher = darker, tighter contact. Live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Contact", meta = (DisplayName = "Contrast", ClampMin = "0.5", ClampMax = "3.0", UIMin = "0.5", UIMax = "3.0"))
	float Contrast = 1.5f;

	/** Softens contact AO edges. 0 = hard creases, 8 = wide soft penumbra. Live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Contact", meta = (DisplayName = "Softness", ClampMin = "0.0", ClampMax = "8.0", UIMin = "0.0", UIMax = "8.0"))
	float Softness = 3.0f;
};

UENUM(BlueprintType)
enum class ERRFGICompositeMode : uint8
{
	Albedo UMETA(DisplayName = "Albedo (keep texture color)"),
	Overlay UMETA(DisplayName = "Overlay (slightly brighter, keeps texture color)"),
	SoftLight UMETA(DisplayName = "Soft Light"),
	Multiply UMETA(DisplayName = "Multiply")
};

/** How overlapping RRF-GI volumes mix with each other. Live — no recapture. */
UENUM(BlueprintType)
enum class ERRFGIVolumeMix : uint8
{
	Combine UMETA(DisplayName = "Combine (finer replaces coarser)"),
	Average UMETA(DisplayName = "Average (can look like they fight)")
};

USTRUCT(BlueprintType)
struct RRFGI_API FRRFGIBounceSettings
{
	GENERATED_BODY()

	/** How GI is mixed with the scene. Overlay / Soft Light keep material color. Live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bounces", meta = (DisplayName = "Blend"))
	ERRFGICompositeMode Blend = ERRFGICompositeMode::Albedo;

	/** First bounce (sun → floor/walls). Live — no recapture. Lower this if the sun patch blows out. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bounces", meta = (DisplayName = "1st Bounce", ClampMin = "0.0", ClampMax = "2.0", UIMin = "0.0", UIMax = "2.0"))
	float First = 0.45f;

	/** Second bounce (lit surfaces → nearby walls). Live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bounces", meta = (DisplayName = "2nd Bounce", ClampMin = "0.0", ClampMax = "2.0", UIMin = "0.0", UIMax = "2.0"))
	float Second = 0.32f;

	/** Third bounce (fill remaining dark walls). Live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bounces", meta = (DisplayName = "3rd Bounce", ClampMin = "0.0", ClampMax = "2.0", UIMin = "0.0", UIMax = "2.0"))
	float Third = 0.18f;

	/** Keep direct sunlight / deferred lights. 1 = GI mostly fills shadows. Soft transition — avoids jagged sun-patch edges. Live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bounces", meta = (DisplayName = "Preserve Direct", ClampMin = "0.0", ClampMax = "1.0", UIMin = "0.0", UIMax = "1.0"))
	float PreserveDirect = 0.82f;
};

USTRUCT(BlueprintType)
struct RRFGI_API FRRFGIBakeSettings
{
	GENERATED_BODY()

	/** Size of the last Store GI blob. Updated after a successful store. */
	UPROPERTY(VisibleAnywhere, Category = "RRF-GI|Bake", meta = (DisplayName = "Saved File Size"))
	FString SavedFileSize = TEXT("Not stored");

	/** Grid actually captured. 4096³ cannot be stored densely; snapshot store max is 256³ (~268 MB). */
	UPROPERTY(VisibleAnywhere, Category = "RRF-GI|Bake", meta = (DisplayName = "Baked Grid"))
	FString BakedGrid = TEXT("—");

	/** Requested cells per axis. Capture snaps to what fits in memory (256³ snapshot / GPU world cap). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "8", ClampMax = "4096", UIMin = "8", UIMax = "4096", DisplayName = "Voxel Grid"))
	int32 Resolution = 256;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	ERRFGIBakeQuality Quality = ERRFGIBakeQuality::Balanced;

	/** GPU = plugin voxel GI. Lumen Snapshot = freeze Lumen-lit SceneColor into the volume (static; live lights come later). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (DisplayName = "Bake Source"))
	ERRFGIBakeSource BakeSource = ERRFGIBakeSource::GPU;

	/** Kept for old bake files. Capture is GPU-only. */
	UPROPERTY()
	ERRFGIBakeDevice BakeDevice = ERRFGIBakeDevice::GPU;

	/** 0 = use Quality preset. Values below 8 are ignored. 8-64 overrides ray count. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "0", ClampMax = "64"))
	int32 MonteCarloSamples = 0;

	/** Hemisphere / occlusion ray length in centimeters. Bounce distance is chosen from the volume size automatically. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "40.0", ClampMax = "4000.0"))
	float OcclusionRayLength = 220.0f;

	/** Darkens corners and creases. 1 = linear, 1.5-2 = stronger contact. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "0.5", ClampMax = "3.0"))
	float AOContrast = 1.45f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	bool bMonteCarlo = true;

	/** Jittered shadow rays for rect / area lights. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	bool bSoftAreaShadows = true;

	/** Trace occupancy toward lights when capturing. Stores a soft shadow mask you can apply to unshadowed realtime lights (floor / wall shadows without Unreal shadow maps). Recapture to apply. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (DisplayName = "Bake Light Shadows"))
	bool bBakeLightShadows = true;

	/** Extra penumbra radius in cm for baked shadows. Larger = blurrier furniture shadows. Recapture to apply. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "4.0", ClampMax = "120.0", UIMin = "4.0", UIMax = "120.0", DisplayName = "Shadow Softness (cm)", EditCondition = "bBakeLightShadows"))
	float BakedShadowSoftnessCm = 28.0f;

	/** Skip empty air and solids. Only voxels near geometry are traced. Faster, less leak. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	bool bSurfaceVoxelsOnly = true;

	/** How far from geometry a voxel is still baked, in centimeters. Thicker = softer walls, thinner = sharper (can hole at 256+). Recapture to apply. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (DisplayName = "Surface Shell (cm)", ClampMin = "8.0", ClampMax = "200.0", UIMin = "8.0", UIMax = "200.0", EditCondition = "bSurfaceVoxelsOnly"))
	float SurfaceShellCm = 24.0f;

	/** How fast baked AO fades away from the surface. 0.5 = long, 2 = tight. Recapture to apply. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (DisplayName = "AO Falloff", ClampMin = "0.25", ClampMax = "4.0", UIMin = "0.25", UIMax = "4.0"))
	float AOFalloff = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "4", ClampMax = "16"))
	int32 BasisCount = RRFGI_BASIS_COUNT;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	bool bIncludeSky = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	bool bIncludeEmissive = true;
};

/** Full look snapshot stored with a bake so reload matches capture. */
USTRUCT()
struct RRFGI_API FRRFGIStoredVolumeState
{
	GENERATED_BODY()

	UPROPERTY()
	FRRFGIBakeSettings Bake;

	UPROPERTY()
	FRRFGIContactSettings Contact;

	UPROPERTY()
	FRRFGIAmbientSettings Ambient;

	UPROPERTY()
	FRRFGIBounceSettings Bounce;

	UPROPERTY()
	float IntensityScale = 1.0f;

	UPROPERTY()
	float FilterStrength = 0.7f;

	UPROPERTY()
	bool bEnabled = true;

	UPROPERTY()
	bool bShowBakePreview = false;

	UPROPERTY()
	ERRFGIPreviewMode PreviewMode = ERRFGIPreviewMode::AmbientOcclusion;

	UPROPERTY()
	float PreviewPointSize = 1.0f;

	UPROPERTY()
	FRRFGIPreviewSettings Preview;

	UPROPERTY()
	FSoftObjectPath AmbientHDRI;
};

USTRUCT()
struct RRFGI_API FRRFGIBakePreviewPoint
{
	GENERATED_BODY()

	UPROPERTY()
	FVector LocalUVW = FVector::ZeroVector;

	UPROPERTY()
	FLinearColor Irradiance = FLinearColor::Black;

	UPROPERTY()
	float AmbientOcclusion = 1.0f;

	UPROPERTY()
	ERRFGIPreviewClass Class = ERRFGIPreviewClass::Wall;
};

USTRUCT()
struct RRFGI_API FRRFGISavedVoxel
{
	GENERATED_BODY()

	UPROPERTY()
	uint32 Index = 0;

	UPROPERTY()
	uint16 IrrR = 0;
	UPROPERTY()
	uint16 IrrG = 0;
	UPROPERTY()
	uint16 IrrB = 0;
	UPROPERTY()
	uint16 IrrA = 0;
	UPROPERTY()
	uint16 VisR = 0;
	UPROPERTY()
	uint16 VisG = 0;
	UPROPERTY()
	uint16 VisB = 0;
	UPROPERTY()
	uint16 VisA = 0;
};
