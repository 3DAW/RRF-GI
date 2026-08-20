// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "SceneViewExtension.h"
#include "RenderGraphResources.h"
#include "HAL/CriticalSection.h"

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

	/** Drop temporal history so the next frames re-evaluate live lights after bake/refresh. */
	void InvalidateTemporalHistory();

	/** After bake/restore: force current-frame GI for a short period (no history smear). */
	void BeginPostBakeWarmup(int32 FrameCount = 48);

private:
	void ApplyLumenOverride(FSceneViewFamily& InViewFamily, FSceneView* InView) const;
	void GatherLightBasis(const FSceneView& View);
	void GatherSceneLights(const FSceneView& View);
	void PublishPassState(const FSceneView& InView);

	struct FRRFGIPassState
	{
		bool bHasVolume = false;
		FTextureRHIRef VolumeIrradiance;
		FTextureRHIRef VolumeVisibility;
		FVector3f VolumeWorldMin = FVector3f::ZeroVector;
		FVector3f VolumeWorldSize = FVector3f::OneVector;
		FVector3f VolumeDimensions = FVector3f(32.0f, 32.0f, 32.0f);
		FVector4f LightBasis[16];
		FVector4f LightPosRadius[16];
		FVector4f LightColorSpot[16];
		FVector4f LightDirType[16];
		uint32 SceneLightCount = 0;
		uint32 RealtimeLightRefreshId = 0;
		float Intensity = 1.0f;
		float ContactRadius = 90.0f;
		float ContactFalloff = 2.0f;
		float AOContrast = 1.5f;
		float ContactStrength = 0.45f;
		float ContactSoftness = 3.0f;
		bool bDenoise = true;
		int32 DenoiseIterations = 4;
		uint32 DenoiseMethod = 0;
		float DenoiseStrength = 1.0f;
		float DenoiseSigmaSpatial = 2.5f;
		float DenoiseSigmaRange = 0.18f;
		int32 DenoiseSearchRadius = 3;
		int32 DenoisePatchRadius = 1;
		float DenoiseWaveletThreshold = 0.06f;
		float TemporalAlpha = 0.12f;
		bool bContactCorrection = true;
		bool bTemporalReconstruction = true;
		bool bScreenSpaceGI = false;
		float ScreenSpaceGIStrength = 0.7f;
		float ScreenSpaceGIDistance = 260.0f;
		float FilterStrength = 0.7f;
		float RealtimeLightSoftness = 3.0f;
		float Bounce1 = 0.45f;
		float Bounce2 = 0.32f;
		float Bounce3 = 0.18f;
		float PreserveDirect = 0.82f;
		uint32 CompositeMode = 0;
		bool bRealtimeLightsEnabled = true;
		int32 DebugMode = 0;
		bool bAmbientEnable = false;
		uint32 bHasAmbientHDRI = 0;
		FTextureRHIRef AmbientHDRI;
		FVector3f AmbientColor = FVector3f(0.85f, 0.9f, 1.0f);
		float AmbientIntensity = 0.35f;
		float AmbientExposure = 0.0f;
		float AmbientContrast = 1.0f;
		float AmbientSaturation = 1.0f;
		float AmbientRotation = 0.0f;
		float AmbientShadowFill = 0.8f;
	};

	FRRFGIPassState CapturePassState() const;

	FVector4f LightBasis[16];
	FVector4f LightPosRadius[16];
	FVector4f LightColorSpot[16];
	FVector4f LightDirType[16];
	uint32 SceneLightCount = 0;
	uint32 SceneLightHash = 0;
	uint32 RealtimeLightRefreshId = 0;
	float Intensity = 1.0f;
	float ContactRadius = 90.0f;
	float ContactFalloff = 2.0f;
	float AOContrast = 1.5f;
	float ContactStrength = 0.45f;
	float ContactSoftness = 3.0f;
	bool bDenoise = true;
	int32 DenoiseIterations = 4;
	uint32 DenoiseMethod = 0;
	float DenoiseStrength = 1.0f;
	float DenoiseSigmaSpatial = 2.5f;
	float DenoiseSigmaRange = 0.18f;
	int32 DenoiseSearchRadius = 3;
	int32 DenoisePatchRadius = 1;
	float DenoiseWaveletThreshold = 0.06f;
	float TemporalAlpha = 0.12f;
	bool bContactCorrection = true;
	bool bTemporalReconstruction = true;
	bool bScreenSpaceGI = false;
	float ScreenSpaceGIStrength = 0.7f;
	float ScreenSpaceGIDistance = 260.0f;
	float FilterStrength = 0.7f;
	float RealtimeLightSoftness = 3.0f;
	float Bounce1 = 0.45f;
	float Bounce2 = 0.32f;
	float Bounce3 = 0.18f;
	float PreserveDirect = 0.82f;
	uint32 CompositeMode = 0;
	bool bRealtimeLightsEnabled = true;
	bool bReplaceLumen = true;
	int32 DebugMode = 0;
	bool bHasVolume = false;
	bool bAmbientEnable = true;
	uint32 bHasAmbientHDRI = 0;
	FTextureRHIRef AmbientHDRI;
	FVector3f AmbientColor = FVector3f(0.85f, 0.9f, 1.0f);
	float AmbientIntensity = 0.35f;
	float AmbientExposure = 0.0f;
	float AmbientContrast = 1.0f;
	float AmbientSaturation = 1.0f;
	float AmbientRotation = 0.0f;
	float AmbientShadowFill = 0.8f;
	FVector3f VolumeWorldMin = FVector3f::ZeroVector;
	FVector3f VolumeWorldSize = FVector3f::OneVector;
	FVector3f VolumeDimensions = FVector3f(32.0f, 32.0f, 32.0f);
	FTextureRHIRef VolumeIrradiance;
	FTextureRHIRef VolumeVisibility;

	struct FHistory
	{
		TRefCountPtr<IPooledRenderTarget> Texture;
		FIntPoint Extent = FIntPoint::ZeroValue;
		FIntRect ViewRect = FIntRect(0, 0, 0, 0);
		uint64 WorldId = 0;
		uint64 VolumePtr = 0;
		uint32 RealtimeLightRefreshId = 0;
		FVector3f VolumeMin = FVector3f::ZeroVector;
		FVector3f VolumeSize = FVector3f::ZeroVector;
	};

	mutable FCriticalSection PassStateCS;
	TMap<uint64, FRRFGIPassState> PassByScene;
	TMap<uint64, TSharedPtr<FHistory>> HistoryByScene;
	/** Game-thread warmup counter; SetupView forces TemporalAlpha=1 while > 0. */
	mutable int32 PostBakeWarmupFrames = 0;
};
