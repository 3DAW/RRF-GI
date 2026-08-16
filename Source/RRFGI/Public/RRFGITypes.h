// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Engine/Texture2D.h"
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
	CPU UMETA(DisplayName = "CPU (collision traces, slower, more exact tris)"),
	GPU UMETA(DisplayName = "GPU (voxel occupancy, much faster)")
};

UENUM(BlueprintType)
enum class ERRFGIBakeQuality : uint8
{
	Fast UMETA(DisplayName = "Fast (8 rays)"),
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

#ifndef RRFGI_MAX_BAKE_RESOLUTION
#define RRFGI_MAX_BAKE_RESOLUTION 2048
#endif
#ifndef RRFGI_MAX_GPU_VOLUME_DIM
#define RRFGI_MAX_GPU_VOLUME_DIM 512
#endif

inline int32 RRFGIRequestedBakeDim(int32 Resolution)
{
	return FMath::Clamp(Resolution, 8, RRFGI_MAX_BAKE_RESOLUTION);
}

inline int32 RRFGIGpuVolumeDim(int32 Resolution)
{
	return FMath::Clamp(Resolution, 8, RRFGI_MAX_GPU_VOLUME_DIM);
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

USTRUCT(BlueprintType)
struct RRFGI_API FRRFGIBakeSettings
{
	GENERATED_BODY()

	/** Size of the last Store GI blob. Updated after a successful store. */
	UPROPERTY(VisibleAnywhere, Category = "RRF-GI|Bake", meta = (DisplayName = "Saved File Size"))
	FString SavedFileSize = TEXT("Not stored");

	/** Voxel grid size along each axis. 256 is sharp; 512 is the GPU VRAM max. 1024–2048 clamp to 512. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "8", ClampMax = "2048"))
	int32 Resolution = 64;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	ERRFGIBakeQuality Quality = ERRFGIBakeQuality::Balanced;

	/** GPU occupancy bake is seconds; CPU collision traces are minutes. Compare both. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	ERRFGIBakeDevice BakeDevice = ERRFGIBakeDevice::GPU;

	/** 0 = use Quality preset. Otherwise overrides ray count (8-64). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "0", ClampMax = "64"))
	int32 MonteCarloSamples = 0;

	/** Hemisphere / occlusion ray length in centimeters. Longer = softer, wider contact. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "40.0", ClampMax = "800.0"))
	float OcclusionRayLength = 220.0f;

	/** Darkens corners and creases. 1 = linear, 1.5-2 = stronger contact. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "0.5", ClampMax = "3.0"))
	float AOContrast = 1.45f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	bool bMonteCarlo = true;

	/** Jittered shadow rays for rect / area lights. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	bool bSoftAreaShadows = true;

	/** Skip empty air and solids. Only voxels near geometry are traced. Faster, less leak. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	bool bSurfaceVoxelsOnly = true;

	/** How far from geometry a voxel is still baked, in centimeters. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "16.0", ClampMax = "200.0", EditCondition = "bSurfaceVoxelsOnly"))
	float SurfaceShellCm = 72.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "4", ClampMax = "16"))
	int32 BasisCount = RRFGI_BASIS_COUNT;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	bool bIncludeSky = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	bool bIncludeEmissive = true;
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
