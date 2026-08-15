#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "RHI.h"
#include "RHIResources.h"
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

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void BeginDestroy() override;

	void CaptureFallbackField(const FBox& WorldBounds, const FRRFGIBakeSettings& Settings);

	FBox GetWorldBounds() const;
	FIntVector GetResolution() const { return Resolution; }
	bool HasGpuData() const { return bHasGpuData; }
	float GetIntensityScale() const { return IntensityScale; }
	const TArray<FRRFGIBakePreviewPoint>& GetBakePreview() const { return BakePreview; }

	void SetIntensityScale(float InScale) { IntensityScale = InScale; }

	/** Render-thread texture. Valid after CaptureFallbackField or a future bake. */
	FTextureRHIRef IrradianceVolumeRHI;
	FTextureRHIRef VisibilityVolumeRHI;

	FVector4f WorldToVolumeScale = FVector4f::Zero();
	FVector4f WorldToVolumeBias = FVector4f::Zero();

private:
	void ReleaseGpuData();
	void UploadVolume_RenderThread(const TArray<FFloat16Color>& Irradiance, const TArray<FFloat16Color>& Visibility, FIntVector Dims);

	void BuildBakePreview(const TArray<FFloat16Color>& Irradiance, const TArray<FFloat16Color>& Visibility, const FBox& WorldBounds, int32 Dim);
	void BlurVolumeField(TArray<FFloat16Color>& Irradiance, TArray<FFloat16Color>& Visibility, int32 Dim);

	FIntVector Resolution = FIntVector(32, 32, 32);
	float IntensityScale = 1.0f;
	bool bHasGpuData = false;
	FBox CapturedWorldBounds = FBox(ForceInit);
	TArray<FRRFGIBakePreviewPoint> BakePreview;
};
