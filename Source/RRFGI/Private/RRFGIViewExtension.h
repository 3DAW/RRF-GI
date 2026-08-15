#pragma once

#include "SceneViewExtension.h"
#include "RenderGraphResources.h"

class FRRFGIViewExtension final : public FSceneViewExtensionBase
{
public:
	FRRFGIViewExtension(const FAutoRegister& AutoRegister);

	virtual void SetupViewFamily(FSceneViewFamily& InViewFamily) override;
	virtual void SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView) override;
	virtual void BeginRenderViewFamily(FSceneViewFamily& InViewFamily) override {}

	virtual void PrePostProcessPass_RenderThread(
		FRDGBuilder& GraphBuilder,
		const FSceneView& View,
		const FPostProcessingInputs& Inputs) override;

	virtual bool IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const override;

private:
	void ApplyLumenOverride(FSceneViewFamily& InViewFamily, FSceneView* InView) const;
	void GatherLightBasis(const FSceneView& View);
	void GatherSceneLights(const FSceneView& View);

	FVector4f LightBasis[16];
	FVector4f LightPosRadius[16];
	FVector4f LightColorSpot[16];
	FVector4f LightDirType[16];
	uint32 SceneLightCount = 0;
	float Intensity = 1.0f;
	float ContactRadius = 1.0f;
	float AOContrast = 1.5f;
	float ContactStrength = 0.9f;
	bool bDenoise = true;
	int32 DenoiseIterations = 5;
	float TemporalAlpha = 0.12f;
	bool bContactCorrection = true;
	bool bTemporalReconstruction = true;
	bool bReplaceLumen = true;
	int32 DebugMode = 0;
	bool bHasVolume = false;
	FVector3f VolumeWorldMin = FVector3f::ZeroVector;
	FVector3f VolumeWorldSize = FVector3f::OneVector;
	FTextureRHIRef VolumeIrradiance;
	FTextureRHIRef VolumeVisibility;

	TRefCountPtr<IPooledRenderTarget> HistoryIndirect;
	FIntPoint HistoryExtent = FIntPoint::ZeroValue;
};
