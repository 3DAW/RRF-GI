// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "RHI.h"
#include "RHIResources.h"
#include "RHIGPUReadback.h"
#include "RRFGITypes.h"
#include "RRFGIVolumeComponent.generated.h"

/**
 * GPU resources and CPU description for one Radiance Response Field volume.
 */
UCLASS(ClassGroup = (Rendering), meta = (BlueprintSpawnableComponent))
class RRFGI_API URRFGIVolumeComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	URRFGIVolumeComponent();

	virtual void OnRegister() override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void BeginDestroy() override;
	virtual void PostLoad() override;
	virtual void Serialize(FArchive& Ar) override;

	void CaptureFallbackField(const FBox& WorldBounds, const FRRFGIBakeSettings& Settings, const FRRFGIPreviewSettings& Preview);

	FBox GetWorldBounds() const;
	FIntVector GetResolution() const { return Resolution; }
	bool HasGpuData() const { return bHasGpuData; }
	bool HasBakedLightShadows() const { return bBakedLightShadows; }
	bool HasSavedBake() const;
	int32 GetSavedVoxelCount() const;
	int32 GetSavedBlobBytes() const { return SavedBakeBlob.Num(); }
	float GetIntensityScale() const { return IntensityScale; }
	const TArray<FRRFGIBakePreviewPoint>& GetBakePreview() const { return BakePreview; }

	void SetIntensityScale(float InScale) { IntensityScale = InScale; }
	void RestoreGpuFromSaved();
	void RebuildBakePreview(const FRRFGIPreviewSettings& Preview);
	bool StoreCapturedGI(const FRRFGIPreviewSettings& Preview);
	void PollPreviewReadback(const FRRFGIPreviewSettings& Preview);
	bool HasPendingPreview() const { return PreviewIrrReadback.IsValid() || PendingPreviewCopy.IsValid(); }
	bool LoadExternalBakeIfNeeded();

	/** Render-thread texture. Valid after CaptureFallbackField or a restore from the saved bake. */
	FTextureRHIRef IrradianceVolumeRHI;
	FTextureRHIRef VisibilityVolumeRHI;

	FVector4f WorldToVolumeScale = FVector4f::Zero();
	FVector4f WorldToVolumeBias = FVector4f::Zero();

private:
	void ReleaseGpuData();
	void UploadVolume_RenderThread(const TArray<FFloat16Color>& Irradiance, const TArray<FFloat16Color>& Visibility, FIntVector Dims);
	void CompactSavedVoxels(const TArray<FFloat16Color>& Irradiance, const TArray<FFloat16Color>& Visibility, int32 Dim);
	void ScatterSavedVoxels(TArray<FFloat16Color>& OutIrradiance, TArray<FFloat16Color>& OutVisibility) const;
	void PackSavedBakeBlob();
	bool UnpackSavedBakeBlob();
	void CaptureSettingsFromOwner();
	void LoadStoredLookFromBlob();
	void ApplySettingsToOwner();
	void MarkOwnerDirty() const;
	void ApplyCapturedBounds(const FBox& WorldBounds);
	FString GetExternalBakePath() const;
	bool WriteExternalBakeFile();
	bool ReadExternalBakeFile();

	void BlurVolumeField(TArray<FFloat16Color>& Irradiance, TArray<FFloat16Color>& Visibility, int32 Dim);
	void BuildBakePreviewFromDense(const TArray<FFloat16Color>& Irradiance, const TArray<FFloat16Color>& Visibility, int32 Dim, const FRRFGIPreviewSettings& Preview);

	UPROPERTY()
	FIntVector Resolution = FIntVector(32, 32, 32);

	UPROPERTY()
	FIntVector SavedResolution = FIntVector::ZeroValue;

	UPROPERTY()
	FBox CapturedWorldBounds = FBox(ForceInit);

	UPROPERTY()
	bool bBakedLightShadows = false;

	UPROPERTY()
	TArray<uint8> SavedBakeBlob;

	UPROPERTY()
	FString StoredBakeRelativePath;

	UPROPERTY()
	FRRFGIStoredVolumeState StoredLook;

	UPROPERTY()
	bool bHasStoredLook = false;

	bool bAppliedStoredLook = false;

	TArray<FRRFGISavedVoxel> SavedVoxels;
	TArray<FRRFGIBakePreviewPoint> BakePreview;

	float IntensityScale = 1.0f;
	bool bHasGpuData = false;
	TArray<FFloat16Color> PreviewGridIrradiance;
	TArray<FFloat16Color> PreviewGridVisibility;
	int32 PreviewGridDim = 0;
	int32 PreviewReadbackCount = 0;
	TSharedPtr<FRHIGPUBufferReadback> PreviewIrrReadback;
	TSharedPtr<FRHIGPUBufferReadback> PreviewVisReadback;

	struct FPreviewCopy
	{
		TArray<FFloat16Color> Irradiance;
		TArray<FFloat16Color> Visibility;
		int32 Dim = 0;
		int32 bDone = 0;
	};
	TSharedPtr<FPreviewCopy> PendingPreviewCopy;
};
