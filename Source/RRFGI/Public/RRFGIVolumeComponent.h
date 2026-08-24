// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "RHI.h"
#include "RHIResources.h"
#include "RHIGPUReadback.h"
#include "Serialization/BulkData.h"
#include "UObject/ObjectSaveContext.h"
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
	virtual void PostDuplicate(EDuplicateMode::Type DuplicateMode) override;
#if WITH_EDITOR
	virtual void PostEditImport() override;
#endif
	virtual void Serialize(FArchive& Ar) override;
	virtual void PreSave(FObjectPreSaveContext ObjectSaveContext) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	void CaptureFallbackField(const FBox& WorldBounds, const FRRFGIBakeSettings& Settings, const FRRFGIPreviewSettings& Preview, bool bHighResDetail = false);

	FBox GetWorldBounds() const;
	FBox GetEvaluateBounds() const;
	FIntVector GetResolution() const { return Resolution; }
	bool HasGpuData() const { return bHasGpuData; }
	bool HasPendingGpuUpload() const { return PendingVolumeUpload.IsValid(); }
	bool IsLumenSnapshot() const { return bLumenSnapshotBake; }
	bool HasBakedLightShadows() const { return bBakedLightShadows; }
	bool HasSavedBake() const;
	int32 GetSavedVoxelCount() const;
	int32 GetSavedBlobBytes() const;
	float GetIntensityScale() const { return IntensityScale; }
	const TArray<FRRFGIBakePreviewPoint>& GetBakePreview() const { return BakePreview; }

	void SetIntensityScale(float InScale) { IntensityScale = InScale; }
	void RestoreGpuFromSaved();
	void RequestGpuRestore();
	void PollPendingGpuUpload();
	void RequestRealtimeLightRefresh();
	uint32 GetRealtimeLightRefreshId() const { return RealtimeLightRefreshId; }
	void EnsureBakeId();
	void AssignNewBakeId();
	void ResetBakeForEditorDuplicate();
	void RebuildBakePreview(const FRRFGIPreviewSettings& Preview);
	bool StoreCapturedGI(const FRRFGIPreviewSettings& Preview);
	bool StoreDenseCpu(const TArray<FFloat16Color>& Irradiance, const TArray<FFloat16Color>& Visibility);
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
	void UploadVolume_RenderThread(const TArray<FFloat16Color>& Irradiance, const TArray<FFloat16Color>& Visibility, FIntVector Dims, bool bWaitForGpu = true);
	void ScatterSavedVoxels(TArray<FFloat16Color>& OutIrradiance, TArray<FFloat16Color>& OutVisibility) const;
	void PackSavedBakeBlob();
	bool UnpackSavedBakeBlob();
	void CaptureSettingsFromOwner();
	void LoadStoredLookFromBlob();
	void ApplySettingsToOwner();
	void MarkOwnerDirty() const;
	void ApplyCapturedBounds(const FBox& WorldBounds);
	void StopRestoreTickIfIdle();
	bool CanUploadGpu() const;
	void ReleaseBakeBulk();
	void CopyBulkToBlob();
	FString GetMapFolderName() const;
	FString MakeSidecarRelativePath() const;
	bool SidecarPathBelongsHere(const FString& RelativePath) const;
	FString GetExternalBakePath() const;
	bool WriteExternalBakeFile();
	bool ReadExternalBakeFile();

	void BuildBakePreviewFromDense(const TArray<FFloat16Color>& Irradiance, const TArray<FFloat16Color>& Visibility, int32 Dim, const FRRFGIPreviewSettings& Preview);

	UPROPERTY()
	FIntVector Resolution = FIntVector(32, 32, 32);

	UPROPERTY()
	FIntVector SavedResolution = FIntVector::ZeroValue;

	UPROPERTY()
	FBox CapturedWorldBounds = FBox(ForceInit);

	UPROPERTY()
	bool bBakedLightShadows = false;

	/** In-memory bake. Not copied through editor duplicate/T3D (that path cannot carry megabytes of bytes). PIE still duplicates it. */
	UPROPERTY(NonPIEDuplicateTransient, TextExportTransient)
	TArray<uint8> SavedBakeBlob;

	UPROPERTY(NonPIEDuplicateTransient, TextExportTransient)
	uint8 bHasBakeBulk = 0;

	UPROPERTY(NonPIEDuplicateTransient, TextExportTransient)
	uint8 bHasCustomBakePayload = 0;

	UPROPERTY()
	int32 BakeSerial = 0;

	FByteBulkData SavedBakeBulk;

	/** Stable per-volume file id. Not copied on alt-drag / duplicate so the new actor gets its own bake. */
	UPROPERTY(DuplicateTransient)
	FGuid BakeId;

	UPROPERTY(DuplicateTransient)
	FString StoredBakeRelativePath;

	UPROPERTY()
	FRRFGIStoredVolumeState StoredLook;

	UPROPERTY()
	bool bHasStoredLook = false;

	bool bAppliedStoredLook = false;
	bool bRestoreInProgress = false;
	bool bLoggedMissingBake = false;
	int32 BakeSerializeDepth = 0;

	TArray<FRRFGISavedVoxel> SavedVoxels;
	TArray<FRRFGIBakePreviewPoint> BakePreview;

	float IntensityScale = 1.0f;
	bool bHasGpuData = false;
	bool bLumenSnapshotBake = false;
	uint32 RealtimeLightRefreshId = 1;
	TArray<FFloat16Color> PreviewGridIrradiance;
	TArray<FFloat16Color> PreviewGridVisibility;
	int32 PreviewGridDim = 0;
	int32 PreviewReadbackCount = 0;
	TSharedPtr<FRHIGPUBufferReadback> PreviewIrrReadback;
	TSharedPtr<FRHIGPUBufferReadback> PreviewVisReadback;

	struct FPendingVolumeUpload
	{
		FTextureRHIRef IrradianceRHI;
		FTextureRHIRef VisibilityRHI;
		int32 bDone = 0;
	};
	TSharedPtr<FPendingVolumeUpload> PendingVolumeUpload;

	struct FPreviewCopy
	{
		TArray<FFloat16Color> Irradiance;
		TArray<FFloat16Color> Visibility;
		int32 Dim = 0;
		int32 bDone = 0;
	};
	TSharedPtr<FPreviewCopy> PendingPreviewCopy;
};
