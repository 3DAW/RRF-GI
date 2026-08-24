// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "SceneViewExtension.h"
#include "RenderGraphResources.h"
#include "HAL/CriticalSection.h"
#include "RRFGITypes.h"

class FRRFGIViewExtension final : public FSceneViewExtensionBase
{
public:
	FRRFGIViewExtension(const FAutoRegister& AutoRegister);

	virtual void SetupViewFamily(FSceneViewFamily& InViewFamily) override;
	virtual void SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView) override;
	virtual void BeginRenderViewFamily(FSceneViewFamily& InViewFamily) override;

	virtual void PrePostProcessPass_RenderThread(
		FRDGBuilder& GraphBuilder,
		const FSceneView& View,
		const FPostProcessingInputs& Inputs) override;

	virtual void SubscribeToPostProcessingPass(
		EPostProcessingPass Pass,
		const FSceneView& InView,
		FPostProcessingPassDelegateArray& InOutPassCallbacks,
		bool bIsPassEnabled) override;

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
	void AddRRFGIPasses(
		FRDGBuilder& GraphBuilder,
		const FSceneView& View,
		FRDGTextureRef SceneColor,
		FRDGTextureRef SceneDepth,
		FRDGTextureRef GBufferA,
		FRDGTextureRef GBufferC);
	FScreenPassTexture AddGIToPostProcessChain(
		FRDGBuilder& GraphBuilder,
		const FSceneView& View,
		const FPostProcessMaterialInputs& Inputs);

	struct FRRFGIPassState
	{
		bool bHasVolume = false;
		FTextureRHIRef VolumeIrradiance;
		FTextureRHIRef VolumeVisibility;
		FTextureRHIRef DetailIrradiance[RRFGI_MAX_DETAIL_VOLUMES];
		FTextureRHIRef DetailVisibility[RRFGI_MAX_DETAIL_VOLUMES];
		FVector4f DetailWorldMin[RRFGI_MAX_DETAIL_VOLUMES];
		FVector4f DetailWorldSize[RRFGI_MAX_DETAIL_VOLUMES];
		FVector4f DetailDimensions[RRFGI_MAX_DETAIL_VOLUMES];
		uint32 DetailCount = 0;
		FVector4f BlockMin[RRFGI_MAX_BLOCK_VOLUMES];
		FVector4f BlockMax[RRFGI_MAX_BLOCK_VOLUMES];
		uint32 BlockCount = 0;
		float RegionFadeCm = RRFGI_REGION_FADE_CM;
		float VolumeIntensity = 1.0f;
		uint32 VolumeMixMode = 0;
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
		bool bScreenSpaceShadows = false;
		float ScreenShadowStrength = 0.85f;
		float ScreenShadowDistanceCm = 380.0f;
		bool bVRThickerScreenShadows = true;
		uint32 ShadowMode = 0;
		bool bRecaptureShadowsWhenLightsMove = false;
		float FilterStrength = 0.7f;
		float RealtimeLightSoftness = 3.0f;
		float BakedShadowStrength = 0.75f;
		float BakedShadowBlur = 3.0f;
		bool bApplyBakedShadows = false;
		bool bLumenSnapshot = false;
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
	bool bScreenSpaceShadows = false;
	float ScreenShadowStrength = 0.85f;
	float ScreenShadowDistanceCm = 380.0f;
	bool bVRThickerScreenShadows = true;
	uint32 ShadowMode = 0;
	bool bRecaptureShadowsWhenLightsMove = false;
	uint32 CachedShadowLightHash = 0;
	uint32 PendingCachedLightHash = 0;
	int32 CachedLightStableFrames = 0;
	float FilterStrength = 0.7f;
	float RealtimeLightSoftness = 3.0f;
	float BakedShadowStrength = 0.75f;
	float BakedShadowBlur = 3.0f;
	bool bApplyBakedShadows = false;
	bool bLumenSnapshot = false;
	bool bSkipPluginGi = false;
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
	FTextureRHIRef DetailIrradiance[RRFGI_MAX_DETAIL_VOLUMES];
	FTextureRHIRef DetailVisibility[RRFGI_MAX_DETAIL_VOLUMES];
	FVector4f DetailWorldMin[RRFGI_MAX_DETAIL_VOLUMES];
	FVector4f DetailWorldSize[RRFGI_MAX_DETAIL_VOLUMES];
	FVector4f DetailDimensions[RRFGI_MAX_DETAIL_VOLUMES];
	uint32 DetailCount = 0;
	FVector4f BlockMin[RRFGI_MAX_BLOCK_VOLUMES];
	FVector4f BlockMax[RRFGI_MAX_BLOCK_VOLUMES];
	uint32 BlockCount = 0;
	float RegionFadeCm = RRFGI_REGION_FADE_CM;
	float VolumeIntensity = 1.0f;
	uint32 VolumeMixMode = 0;

	struct FHistory
	{
		TRefCountPtr<IPooledRenderTarget> Texture;
		TRefCountPtr<IPooledRenderTarget> Shadow;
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
