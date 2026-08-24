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

	/** GI add on top of Unreal lighting. Does not control baked occupancy shadows — those stay at any intensity. 1 is normal. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ClampMin = "0.0"))
	float IntensityScale = 1.0f;

	/** How far past this volume's faces GI blends into a neighboring parent, in cm. Larger = no hard seam. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ClampMin = "40.0", ClampMax = "400.0", UIMin = "40.0", UIMax = "400.0", DisplayName = "Blend Fade (cm)"))
	float BlendFadeCm = 220.0f;

	/** Overlapping volumes: Combine lets the denser bake win inside its box. Average mixes both and often looks like fighting. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (DisplayName = "Volume Mix"))
	ERRFGIVolumeMix VolumeMix = ERRFGIVolumeMix::Combine;

	/** Runtime cleanup only. 0 = sharp voxels, 1 = smooth. Change this live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float FilterStrength = 0.7f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI")
	bool bEnabled = true;

	/** Engine Lumen for the whole view. Off stops all Lumen rays. On lets Lumen light outside this volume. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (DisplayName = "Lumen"))
	bool bLumen = true;

	/** After bake: show the stored GI inside this box instead of live Lumen. The rest of the level still uses Lumen. Lumen still traces the full view (Unreal has no per-box ray cutoff); uncheck Lumen to stop all rays. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI", meta = (DisplayName = "Freeze inside volume", EditCondition = "bLumen"))
	bool bFreezeInsideVolume = true;

	/** When enabled, changing scene lights invalidates RRF-GI temporal history so the composite updates. Does not re-add deferred lights (that double-lit and washed the image). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Runtime")
	bool bRealtimeLightsEnabled = true;

	/** Fake soft penumbra on hard deferred shadow *lighting* only (does not blur textures). 0 = off. Does not change Unreal light Source Radius. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "40.0"))
	float RealtimeLightSoftness = 8.0f;

	/** Darken unshadowed realtime lights using the baked occupancy-to-light mask. 0 = off. Recapture with Bake Light Shadows on. Live — no recapture. Does not raise GI intensity. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "1.0", DisplayName = "Baked Shadow Strength"))
	float BakedShadowStrength = 0.9f;

	/** Screen blur of the shadow mask, in pixels. Softens occupancy and screen-space umbra. Live — no recapture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "16.0", DisplayName = "Baked Shadow Blur"))
	float BakedShadowBlur = 7.0f;

	/** Realtime = screen-space light rays every frame. Cached = baked occupancy + (on Lowest) screen-space light shadows — UE has no shadow maps on Lowest. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Runtime", meta = (DisplayName = "Shadow Mode"))
	ERRFGIShadowMode ShadowMode = ERRFGIShadowMode::CachedWorldSpace;

	/** When Cached: recapture occupancy light shadows if scene lights move. Can hitch in the editor while dragging a light. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Runtime", meta = (DisplayName = "Recapture When Lights Move", EditCondition = "ShadowMode == ERRFGIShadowMode::CachedWorldSpace"))
	bool bRecaptureShadowsWhenLightsMove = false;

	/** Depth-buffer shadows from scene lights. On Lowest always used (no engine shadow maps). On High+Cached, ignored. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Runtime", meta = (ClampMin = "0.0", ClampMax = "1.0", DisplayName = "Screen Shadow Strength", EditCondition = "ShadowMode == ERRFGIShadowMode::RealtimeScreenSpace"))
	float ScreenShadowStrength = 0.92f;

	/** How far screen-space light rays march, in centimeters. Near steps stay dense — raising this extends reach without skipping furniture. Live. Ignored in Cached mode. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Runtime", meta = (ClampMin = "40.0", ClampMax = "800.0", DisplayName = "Screen Shadow Distance (cm)", EditCondition = "ShadowMode == ERRFGIShadowMode::RealtimeScreenSpace"))
	float ScreenShadowDistanceCm = 280.0f;

	/** In VR / stereo, thicken screen-space shadows so both eyes match better. Uncheck to use the same thin rays as desktop. Ignored in Cached mode. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "RRF-GI|Runtime", meta = (DisplayName = "VR Thicker Screen Shadows", EditCondition = "ShadowMode == ERRFGIShadowMode::RealtimeScreenSpace"))
	bool bVRThickerScreenShadows = true;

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
#if WITH_EDITOR
	virtual void PostEditImport() override;
#endif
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
