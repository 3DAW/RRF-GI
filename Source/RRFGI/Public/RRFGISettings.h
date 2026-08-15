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

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "8.0"))
	float ContactRadius = 1.0f;

	/** How hard screen-space contact darkens creases. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.5", ClampMax = "3.0"))
	float AOContrast = 1.5f;

	/** How much contact AO multiplies direct lighting (0=off, 1=full). */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float ContactStrength = 0.9f;

	/** Edge-aware A-trous wavelet denoise of the GI buffer. Smooths Monte Carlo splotches at runtime. */
	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime")
	bool bDenoise = true;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "1", ClampMax = "6"))
	int32 DenoiseIterations = 5;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "1", ClampMax = "16"))
	int32 MaxDynamicLights = 16;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime")
	bool bUseSkyLight = true;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Fallback")
	bool bAllowUnbakedFallback = true;
};
