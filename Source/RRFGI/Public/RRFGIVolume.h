// Copyright 2026 3DAW. All Rights Reserved.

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

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ShowOnlyInnerProperties))
	FRRFGIBakeSettings BakeSettings;

	/** HDRI / color fill for dark walls. Change live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ShowOnlyInnerProperties))
	FRRFGIAmbientSettings Ambient;

	/** Crease / contact shadows on direct lighting. Change live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ShowOnlyInnerProperties))
	FRRFGIContactSettings Contact;

	/** 1st / 2nd / 3rd bounce mix. Change live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ShowOnlyInnerProperties))
	FRRFGIBounceSettings Bounce;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ClampMin = "0.0"))
	float IntensityScale = 1.0f;

	/** Runtime cleanup only. 0 = sharp voxels, 1 = smooth. Change this live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float FilterStrength = 0.7f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	bool bEnabled = true;

	/** When enabled, changing scene lights invalidates RRF-GI temporal history so the composite updates. Does not re-add deferred lights (that double-lit and washed the image). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Runtime")
	bool bRealtimeLightsEnabled = true;

	/** Fake soft penumbra on hard deferred shadow *lighting* only (does not blur textures). 0 = off. Does not change Unreal light Source Radius. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "40.0"))
	float RealtimeLightSoftness = 8.0f;

	/** After a bake finishes, invalidate the plugin history once so realtime light contribution refreshes immediately. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Runtime")
	bool bRefreshRealtimeLightsAfterBake = true;

	/** Size of the GI blob stored in the level. */
	UPROPERTY(VisibleAnywhere, Category = "RRF-GI", meta = (DisplayName = "Saved File Size"))
	FString SavedGIFileSize = TEXT("Not stored");

	/** Draw colored voxels after capture so you can see irradiance / AO / corners. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Preview")
	bool bShowBakePreview = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Preview")
	ERRFGIPreviewMode PreviewMode = ERRFGIPreviewMode::AmbientOcclusion;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Preview", meta = (ClampMin = "0.5", ClampMax = "40.0"))
	float PreviewPointSize = 1.0f;

	/** Wall / edge / corner / empty densities. Change these without recapturing. Save the level to keep the bake. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Preview")
	FRRFGIPreviewSettings PreviewSettings;

	UFUNCTION(BlueprintCallable, CallInEditor, Category = "RRF-GI")
	void CaptureFallbackField();

	/** Writes the captured GI into the level so it survives closing the project. */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "RRF-GI", meta = (DisplayName = "Store GI"))
	void StoreGI();

	/** Invalidates the cached RRF-GI history once so live lights are rebuilt on the next frame. */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "RRF-GI|Runtime", meta = (DisplayName = "Refresh Realtime Lights"))
	void RefreshRealtimeLights();

	virtual void PostActorCreated() override;
	virtual void PostDuplicate(EDuplicateMode::Type DuplicateMode) override;
	virtual void PostLoad() override;
	virtual void PostRegisterAllComponents() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual bool ShouldTickIfViewportsOnly() const override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Destroyed() override;

#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
	void EnsureDefaultBrush();
	void DrawBakePreview() const;
	void RefreshSavedGIFileSize(bool bRefreshDetails = false);
#endif
};
