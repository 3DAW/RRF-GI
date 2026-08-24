// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "RRFGITypes.h"
#include "RRFGISettings.generated.h"

UCLASS(Config = Engine, DefaultConfig, meta = (DisplayName = "RRF-GI"))
class RRFGI_API URRFGISettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	URRFGISettings();

	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }
	virtual FName GetSectionName() const override { return TEXT("RRFGI"); }

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI", meta = (ConsoleVariable = "r.RRFGI.Enable"))
	bool bEnable = true;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI", meta = (ClampMin = "0.0", ClampMax = "8.0"))
	float Intensity = 1.0f;

	/** When enabled, RRF-GI owns dynamic GI: Lumen GI/reflections are forced off for those views. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI")
	bool bReplaceLumen = true;

	/** Steal SkyLight SH/color into RRF-GI and disable engine sky lighting / reflection-environment IBL. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI")
	bool bOverrideSkyLight = true;

	/** 0=lit, 1=GI only, 2=contact AO, 3=heatmap, 4=corners/edges, 5=raw GI. Green/yellow square proves the pass ran. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI", meta = (ClampMin = "0", ClampMax = "5", ConsoleVariable = "r.RRFGI.Visualize"))
	int32 Visualize = 0;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime")
	bool bContactCorrection = true;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime")
	bool bTemporalReconstruction = true;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float TemporalAlpha = 0.12f;

	/** How far contact shadows reach. Overridden per volume (Contact Radius). */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "8.0"))
	float ContactRadius = 1.0f;

	/** How hard screen-space contact darkens creases. Overridden per volume (Contact Contrast). */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.5", ClampMax = "3.0"))
	float AOContrast = 1.5f;

	/** How much contact AO multiplies direct lighting (0=off, 1=full). Overridden per volume (Contact Strength). */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float ContactStrength = 0.9f;

	/** Master switch for GI denoise. Off skips every denoise pass. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Denoise")
	bool bDenoise = true;

	/** Quick looks. Pick a Try: preset, then switch to Custom to tweak knobs. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Denoise")
	ERRFGIDenoisePreset DenoisePreset = ERRFGIDenoisePreset::BalancedATrous;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Denoise", meta = (EditCondition = "bDenoise && DenoisePreset == ERRFGIDenoisePreset::Custom"))
	ERRFGIDenoiseMethod DenoiseMethod = ERRFGIDenoiseMethod::ATrous;

	/** A-trous / wavelet scales. Bilateral and NLM use 1 pass. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Denoise", meta = (ClampMin = "1", ClampMax = "6", EditCondition = "bDenoise"))
	int32 DenoiseIterations = 4;

	/** Blend of denoised vs raw GI. 1 = full filter. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Denoise", meta = (ClampMin = "0.0", ClampMax = "1.0", EditCondition = "bDenoise"))
	float DenoiseStrength = 1.0f;

	/** Bilateral spatial radius in pixels. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Denoise", meta = (ClampMin = "0.5", ClampMax = "8.0", EditCondition = "bDenoise"))
	float DenoiseSigmaSpatial = 2.5f;

	/** Bilateral / NLM range sigma. Smaller = sharper, more noise. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Denoise", meta = (ClampMin = "0.02", ClampMax = "1.0", EditCondition = "bDenoise"))
	float DenoiseSigmaRange = 0.18f;

	/** NLM search window radius in pixels (3 = 7x7). Higher is slower. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Denoise", meta = (ClampMin = "1", ClampMax = "5", EditCondition = "bDenoise"))
	int32 DenoiseSearchRadius = 3;

	/** NLM patch radius (1 = 3x3). */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Denoise", meta = (ClampMin = "1", ClampMax = "2", EditCondition = "bDenoise"))
	int32 DenoisePatchRadius = 1;

	/** Wavelet coefficient threshold. Higher = smoother, more detail loss. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Denoise", meta = (ClampMin = "0.0", ClampMax = "0.5", EditCondition = "bDenoise"))
	float DenoiseWaveletThreshold = 0.06f;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "1", ClampMax = "16"))
	int32 MaxDynamicLights = 16;

	/** Screen-space GI (SM5 compute, no RT cores). Adds nearby visible bounce. Off by default — it grains and ghosts while the camera moves. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime")
	bool bScreenSpaceGI = false;

	/** How much visible-screen bounce to add. 0 = baked field only. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "2.0", EditCondition = "bScreenSpaceGI"))
	float ScreenSpaceGIStrength = 0.7f;

	/** How far screen-space rays travel, in centimeters. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "40.0", ClampMax = "600.0", EditCondition = "bScreenSpaceGI"))
	float ScreenSpaceGIDistance = 260.0f;

	/** Depth-buffer shadows toward scene lights when Unreal shadow maps are off (Lowest). No extra voxels. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime")
	bool bScreenSpaceShadows = true;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime")
	bool bUseSkyLight = true;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Fallback")
	bool bAllowUnbakedFallback = true;

#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif
	void ApplyDenoisePreset();
};
