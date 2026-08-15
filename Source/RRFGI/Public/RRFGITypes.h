#pragma once

#include "CoreMinimal.h"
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

USTRUCT(BlueprintType)
struct RRFGI_API FRRFGIBakeSettings
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "4", ClampMax = "128"))
	int32 Resolution = 32;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake", meta = (ClampMin = "4", ClampMax = "16"))
	int32 BasisCount = RRFGI_BASIS_COUNT;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	bool bIncludeSky = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Bake")
	bool bIncludeEmissive = true;
};
