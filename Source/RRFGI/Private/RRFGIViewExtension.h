#pragma once

#include "SceneViewExtension.h"
#include "RenderGraphResources.h"

class FRRFGIViewExtension final : public FSceneViewExtensionBase
{
public:
	FRRFGIViewExtension(const FAutoRegister& AutoRegister);

	virtual void SetupViewFamily(FSceneViewFamily& InViewFamily) override {}
	virtual void SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView) override;
	virtual void BeginRenderViewFamily(FSceneViewFamily& InViewFamily) override {}

	virtual void PrePostProcessPass_RenderThread(
		FRDGBuilder& GraphBuilder,
		const FSceneView& View,
		const FPostProcessingInputs& Inputs) override;

	virtual bool IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const override;

private:
	void GatherLightBasis(const FSceneView& View);

	FVector4f LightBasis[16];
	float Intensity = 1.0f;
	float ContactRadius = 1.5f;
	float TemporalAlpha = 0.12f;
	bool bContactCorrection = true;
	bool bTemporalReconstruction = true;
	bool bHasVolume = false;
	FVector3f VolumeWorldMin = FVector3f::ZeroVector;
	FVector3f VolumeWorldSize = FVector3f::OneVector;
	FTextureRHIRef VolumeIrradiance;
	FTextureRHIRef VolumeVisibility;

	TRefCountPtr<IPooledRenderTarget> HistoryIndirect;
	TRefCountPtr<IPooledRenderTarget> HistoryDepth;
	FIntPoint HistoryExtent = FIntPoint::ZeroValue;
};
