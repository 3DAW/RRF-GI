// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Volume.h"
#include "RRFGITypes.h"
#include "RRFGIRegionVolume.generated.h"

class URRFGIVolumeComponent;
class ARRFGIVolume;

/**
 * Base brush for helper GI regions. These are not parent volumes and never
 * compete for camera selection.
 */
UCLASS(Abstract, hidecategories = (Collision, Brush, Attachment))
class RRFGI_API ARRFGIRegionVolume : public AVolume
{
	GENERATED_BODY()

public:
	ARRFGIRegionVolume();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	bool bEnabled = true;

	FBox GetRegionBounds() const;

	virtual void PostActorCreated() override;
	virtual void PostLoad() override;
	virtual void PostRegisterAllComponents() override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Destroyed() override;

#if WITH_EDITOR
	void EnsureDefaultBrush();
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

protected:
	void RegisterWithSubsystem();
	void UnregisterFromSubsystem();
};

/** High-resolution bake that deepens occupancy/shadows inside its box; parent GI color stays. */
UCLASS(Blueprintable, hidecategories = (Collision, Brush, Attachment), meta = (DisplayName = "RRFGI Detail Volume"))
class RRFGI_API ARRFGIDetailVolume : public ARRFGIRegionVolume
{
	GENERATED_BODY()

public:
	ARRFGIDetailVolume();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "RRF-GI")
	TObjectPtr<URRFGIVolumeComponent> ResponseField;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ShowOnlyInnerProperties))
	FRRFGIBakeSettings BakeSettings;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	bool bOverrideQuality = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Preview")
	FRRFGIPreviewSettings PreviewSettings;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ClampMin = "0.0"))
	float IntensityScale = 1.0f;

	/** How far from the box faces the detail fade into the parent, in cm. Larger = no visible cube edge. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ClampMin = "20.0", ClampMax = "400.0", UIMin = "20.0", UIMax = "400.0", DisplayName = "Blend Fade (cm)"))
	float BlendFadeCm = 160.0f;

	UFUNCTION(BlueprintCallable, CallInEditor, Category = "RRF-GI")
	void CaptureFallbackField();

	/** Writes this detail bake into the level. Capture first if Status says not stored. */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "RRF-GI", meta = (DisplayName = "Store GI"))
	void StoreGI();

	/** Empty until you capture this actor or recapture the overlapping parent volume. */
	UPROPERTY(VisibleAnywhere, Category = "RRF-GI")
	FString Status = TEXT("Not captured");

	void CaptureFromParent(const ARRFGIVolume& Parent);
	void RefreshStatus();

	virtual void Tick(float DeltaSeconds) override;
	virtual bool ShouldTickIfViewportsOnly() const override;
	virtual void PostDuplicate(EDuplicateMode::Type DuplicateMode) override;
};

/** Dims evaluated GI inside this box. Bounce still bakes through unless Cut Bake is on. */
UCLASS(Blueprintable, hidecategories = (Collision, Brush, Attachment), meta = (DisplayName = "RRFGI Block Volume"))
class RRFGI_API ARRFGIBlockVolume : public ARRFGIRegionVolume
{
	GENERATED_BODY()

public:
	ARRFGIBlockVolume();

	/** How much GI (and Lowest occupancy shadows) to remove at the center. 0 = no change, 1 = fully dark. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float Amount = 0.9f;

	/** Distance in cm from the box faces inward over which Amount ramps in. Clamped to the box so thin slabs still reach full Amount. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ClampMin = "1.0", ClampMax = "400.0", DisplayName = "Fade (cm)"))
	float FadeCm = 80.0f;

	/** Clear occupancy here at bake so bounce cannot travel through the box. Off = compose at evaluate only. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	bool bCutBake = false;
};

struct FRRFGIBlockRegion
{
	FBox Bounds = FBox(ForceInit);
	float FadeCm = 80.0f;
	float Amount = 0.9f;
	bool bCutBake = false;
};

/** Box-shaped emitter: live glow plus bounce when the parent is recaptured. */
UCLASS(Blueprintable, hidecategories = (Collision, Brush, Attachment), meta = (DisplayName = "RRFGI Beacon Volume"))
class RRFGI_API ARRFGIBeaconVolume : public ARRFGIRegionVolume
{
	GENERATED_BODY()

public:
	ARRFGIBeaconVolume();

	/** Tint. Intensity is the brightness — a dark swatch still glows. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	FLinearColor Color = FLinearColor(1.0f, 0.92f, 0.78f);

	/** Live fill in the box. Recapture the parent to bake bounce from this beacon. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ClampMin = "0.0", ClampMax = "200.0"))
	float Intensity = 12.0f;

	/** Extra falloff past the box, in cm. Negative = use the box extent. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ClampMin = "-1.0", ClampMax = "2000.0"))
	float AttenuationExtra = -1.0f;

	float GetFalloffExtraCm() const;
};

void RRFGICollectBlockRegions(const UWorld* World, const FBox& Query, TArray<FRRFGIBlockRegion>& OutRegions, int32 MaxCount = RRFGI_MAX_BLOCK_VOLUMES);
void RRFGICollectBlockBoxes(const UWorld* World, const FBox& Query, TArray<FBox>& OutBoxes, int32 MaxCount = RRFGI_MAX_BLOCK_VOLUMES);
void RRFGICollectOverlappingDetails(const UWorld* World, const FBox& Query, TArray<ARRFGIDetailVolume*>& OutDetails);
ARRFGIVolume* RRFGIFindOverlappingParent(const UWorld* World, const FBox& Query);
