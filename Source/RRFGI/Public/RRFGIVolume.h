#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Volume.h"
#include "RRFGITypes.h"
#include "RRFGIVolume.generated.h"

class URRFGIVolumeComponent;

/**
 * World volume that owns a Radiance Response Field.
 * Place one (or more) around authored spaces. Bake fills local response cells;
 * runtime evaluates current lights against those cells.
 */
UCLASS(Blueprintable, hidecategories = (Collision, Brush, Attachment))
class RRFGI_API ARRFGIVolume : public AVolume
{
	GENERATED_BODY()

public:
	ARRFGIVolume();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RRF-GI")
	TObjectPtr<URRFGIVolumeComponent> ResponseField;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	FRRFGIBakeSettings BakeSettings;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ClampMin = "0.0"))
	float IntensityScale = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	bool bEnabled = true;

	UFUNCTION(BlueprintCallable, CallInEditor, Category = "RRF-GI")
	void CaptureFallbackField();

	virtual void PostRegisterAllComponents() override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
};
