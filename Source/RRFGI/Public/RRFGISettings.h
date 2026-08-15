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

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime")
	bool bContactCorrection = true;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime")
	bool bTemporalReconstruction = true;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float TemporalAlpha = 0.12f;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "8.0"))
	float ContactRadius = 1.5f;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime", meta = (ClampMin = "1", ClampMax = "16"))
	int32 MaxDynamicLights = 8;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Runtime")
	bool bUseSkyLight = true;

	UPROPERTY(EditAnywhere, Config, Category = "RRF-GI|Fallback")
	bool bAllowUnbakedFallback = true;
};
