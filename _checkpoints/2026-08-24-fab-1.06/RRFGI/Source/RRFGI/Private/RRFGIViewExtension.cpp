// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIViewExtension.h"
#include "RRFGIShaders.h"
#include "RRFGISettings.h"
#include "RRFGISubsystem.h"
#include "RRFGIVolume.h"
#include "RRFGIVolumeComponent.h"
#include "RRFGIRegionVolume.h"
#include "RRFGISceneLights.h"
#include "RRFGILumenSnapshot.h"

#include "SceneView.h"
#include "SceneRendering.h"
#include "SceneTexturesConfig.h"
#include "SystemTextures.h"
#include "PostProcess/PostProcessInputs.h"
#include "PostProcess/PostProcessMaterialInputs.h"
#include "SceneTextures.h"
#include "HAL/IConsoleManager.h"
#include "ScreenPass.h"
#include "RenderTargetPool.h"
#include "RenderGraphUtils.h"
#include "GlobalShader.h"
#include "Engine/Engine.h"
#include "IXRTrackingSystem.h"
#include "SceneInterface.h"
#include "EngineUtils.h"
#include "UObject/UObjectIterator.h"
#include "Components/SkyLightComponent.h"
#include "ShowFlags.h"
#include "Engine/Scene.h"
#include "Engine/EngineTypes.h"
#include "Math/SHMath.h"
#include "Engine/Texture2D.h"
#include "TextureResource.h"
#include "Misc/ScopeLock.h"
#include "HAL/CriticalSection.h"

static_assert(RRFGI_MAX_DETAIL_VOLUMES == 8, "RRFGIEvaluate.usf and RRFGIShaders.h detail slots must stay at 8.");

namespace RRFGI
{
	static TAutoConsoleVariable<int32> CVarEnable(
		TEXT("r.RRFGI.Enable"),
		1,
		TEXT("Enable Radiance Response Field GI (0/1)."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<float> CVarIntensity(
		TEXT("r.RRFGI.Intensity"),
		1.0f,
		TEXT("RRF-GI indirect intensity."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<int32> CVarReplaceLumen(
		TEXT("r.RRFGI.ReplaceLumen"),
		1,
		TEXT("When 1, disable Lumen GI/reflections on RRF-GI views so this plugin is the dynamic GI method."),
		ECVF_Default);

	static TAutoConsoleVariable<int32> CVarOverrideSkyLight(
		TEXT("r.RRFGI.OverrideSkyLight"),
		1,
		TEXT("When 1, disable engine sky lighting and reflection-environment IBL; RRF-GI consumes the SkyLight instead."),
		ECVF_Default);

	static TAutoConsoleVariable<int32> CVarVisualize(
		TEXT("r.RRFGI.Visualize"),
		0,
		TEXT("RRF-GI debug view: 0=lit, 1=GI only, 2=contact AO, 3=heatmap, 4=corners/edges, 5=raw GI. Corner square is green with a volume."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<int32> CVarDenoise(
		TEXT("r.RRFGI.Denoise"),
		1,
		TEXT("GI denoise master switch (0/1). Method comes from Project Settings → RRF-GI → Denoise."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<float> CVarFilter(
		TEXT("r.RRFGI.Filter"),
		-1.0f,
		TEXT("Runtime GI cleanup: 0=sharp, 1=smooth. -1 uses the volume Filter Strength. Live, no recapture."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<int32> CVarSSGI(
		TEXT("r.RRFGI.SSGI"),
		0,
		TEXT("Screen-space GI mixed with the baked field. 0=off, 1=on. Off by default — it grains and ghosts while moving."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<int32> CVarSSShadows(
		TEXT("r.RRFGI.SSShadows"),
		1,
		TEXT("Screen-space light shadows when Unreal shadow maps are off (Lowest). 0=off 1=on. No extra voxels."),
		ECVF_RenderThreadSafe);

	FVector3f BasisDirection(int32 Index, int32 Count)
	{
		const float Phi = 3.14159265359f * (3.0f - FMath::Sqrt(5.0f));
		const float Y = 1.0f - (static_cast<float>(Index) / FMath::Max(1, Count - 1)) * 2.0f;
		const float Radius = FMath::Sqrt(FMath::Max(0.0f, 1.0f - Y * Y));
		const float Theta = Phi * static_cast<float>(Index);
		return FVector3f(FMath::Cos(Theta) * Radius, Y, FMath::Sin(Theta) * Radius);
	}
}

FRRFGIViewExtension::FRRFGIViewExtension(const FAutoRegister& AutoRegister)
	: FSceneViewExtensionBase(AutoRegister)
{
	for (int32 i = 0; i < 16; ++i)
	{
		LightBasis[i] = FVector4f::Zero();
		LightPosRadius[i] = FVector4f::Zero();
		LightColorSpot[i] = FVector4f::Zero();
		LightDirType[i] = FVector4f::Zero();
	}
}

bool FRRFGIViewExtension::IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const
{
	if (RRFGI::CVarEnable.GetValueOnAnyThread() == 0)
	{
		return false;
	}

	const URRFGISubsystem* Subsystem = URRFGISubsystem::Get(Context.GetWorld());
	return Subsystem && Subsystem->HasEnabledVolume();
}

void FRRFGIViewExtension::InvalidateTemporalHistory()
{
	// Extension lifetime matches the module; safe to capture this for one render flush.
	FRRFGIViewExtension* Self = this;
	ENQUEUE_RENDER_COMMAND(RRFGIInvalidateTemporalHistory)(
		[Self](FRHICommandListImmediate& /*RHICmdList*/)
		{
			Self->HistoryByScene.Empty();
		});
}

void FRRFGIViewExtension::BeginPostBakeWarmup(int32 FrameCount)
{
	PostBakeWarmupFrames = FMath::Clamp(FrameCount, 1, 120);
	InvalidateTemporalHistory();
}

void FRRFGIViewExtension::ApplyLumenOverride(FSceneViewFamily& InViewFamily, FSceneView* InView) const
{
	if (RRFGILumenSnapshot::IsCapturing())
	{
		return;
	}
	const UWorld* World = InViewFamily.Scene ? InViewFamily.Scene->GetWorld() : nullptr;
	if (!World || !World->bIsWorldInitialized)
	{
		return;
	}
	const URRFGISubsystem* Subsystem = URRFGISubsystem::Get(World);
	if (!Subsystem || !Subsystem->HasEnabledVolume())
	{
		return;
	}

	bool bForceLumenOff = false;
	bool bForceLumenOn = false;
	bool bSnapshotVolume = false;
	for (const TWeakObjectPtr<ARRFGIVolume>& WeakVolume : Subsystem->GetVolumes())
	{
		const ARRFGIVolume* Volume = WeakVolume.Get();
		if (!Volume || !Volume->bEnabled)
		{
			continue;
		}
		if (Volume->bLumen)
		{
			bForceLumenOn = true;
		}
		else
		{
			bForceLumenOff = true;
		}
		if (Volume->ResponseField && Volume->ResponseField->IsLumenSnapshot())
		{
			bSnapshotVolume = true;
		}
	}
	if (bForceLumenOff)
	{
		bForceLumenOn = false;
	}

	if (bForceLumenOn)
	{
		return;
	}

	const URRFGISettings* Settings = GetDefault<URRFGISettings>();
	const bool bReplace =
		bForceLumenOff ||
		((Settings ? Settings->bReplaceLumen : true) &&
		RRFGI::CVarReplaceLumen.GetValueOnGameThread() != 0);

	if (!bReplace)
	{
		return;
	}

	InViewFamily.EngineShowFlags.SetLumenGlobalIllumination(false);
	InViewFamily.EngineShowFlags.SetLumenReflections(false);

	static const IConsoleVariable* RShadowQuality = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ShadowQuality"));
	static const IConsoleVariable* SgShadowQuality = IConsoleManager::Get().FindConsoleVariable(TEXT("sg.ShadowQuality"));
	const bool bEngineShadowsOff =
		(RShadowQuality && RShadowQuality->GetInt() <= 0) ||
		(SgShadowQuality && SgShadowQuality->GetInt() <= 0);

	const bool bOverrideSky =
		(Settings ? Settings->bOverrideSkyLight : true) &&
		RRFGI::CVarOverrideSkyLight.GetValueOnGameThread() != 0;
	if (bOverrideSky && !bEngineShadowsOff && !bSnapshotVolume)
	{
		InViewFamily.EngineShowFlags.SetSkyLighting(false);
		InViewFamily.EngineShowFlags.SetReflectionEnvironment(false);
	}

	if (InView)
	{
		InView->FinalPostProcessSettings.bOverride_DynamicGlobalIlluminationMethod = true;
		InView->FinalPostProcessSettings.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::None;
		InView->FinalPostProcessSettings.bOverride_ReflectionMethod = true;
		InView->FinalPostProcessSettings.ReflectionMethod = EReflectionMethod::None;
	}
}

void FRRFGIViewExtension::SetupViewFamily(FSceneViewFamily& InViewFamily)
{
	ApplyLumenOverride(InViewFamily, nullptr);
}

void FRRFGIViewExtension::BeginRenderViewFamily(FSceneViewFamily& InViewFamily)
{
	ApplyLumenOverride(InViewFamily, nullptr);
}

void FRRFGIViewExtension::SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView)
{
	ApplyLumenOverride(InViewFamily, &InView);

	const URRFGISettings* Settings = GetDefault<URRFGISettings>();
	Intensity = Settings ? Settings->Intensity * RRFGI::CVarIntensity.GetValueOnGameThread() : 1.0f;
	ContactRadius = Settings ? FMath::Clamp(Settings->ContactRadius, 0.25f, 8.0f) * 90.0f : 90.0f;
	ContactFalloff = 2.0f;
	AOContrast = Settings ? Settings->AOContrast : 1.5f;
	ContactStrength = Settings ? Settings->ContactStrength * 0.45f : 0.45f;
	bDenoise = (Settings ? Settings->bDenoise : true) && RRFGI::CVarDenoise.GetValueOnGameThread() != 0;
	DenoiseIterations = Settings ? FMath::Clamp(Settings->DenoiseIterations, 1, 6) : 4;
	DenoiseMethod = 0;
	DenoiseStrength = Settings ? FMath::Clamp(Settings->DenoiseStrength, 0.0f, 1.0f) : 1.0f;
	DenoiseSigmaSpatial = Settings ? Settings->DenoiseSigmaSpatial : 2.5f;
	DenoiseSigmaRange = Settings ? Settings->DenoiseSigmaRange : 0.18f;
	DenoiseSearchRadius = Settings ? FMath::Clamp(Settings->DenoiseSearchRadius, 1, 5) : 3;
	DenoisePatchRadius = Settings ? FMath::Clamp(Settings->DenoisePatchRadius, 1, 2) : 1;
	DenoiseWaveletThreshold = Settings ? Settings->DenoiseWaveletThreshold : 0.06f;
	if (Settings)
	{
		ERRFGIDenoisePreset Preset = Settings->DenoisePreset;
		ERRFGIDenoiseMethod Method = Settings->DenoiseMethod;
		if (Preset == ERRFGIDenoisePreset::Off)
		{
			bDenoise = false;
		}
		else if (Preset == ERRFGIDenoisePreset::FastBilateral)
		{
			Method = ERRFGIDenoiseMethod::Bilateral;
			DenoiseIterations = 1;
			DenoiseSigmaSpatial = 2.2f;
			DenoiseSigmaRange = 0.16f;
		}
		else if (Preset == ERRFGIDenoisePreset::BalancedATrous)
		{
			Method = ERRFGIDenoiseMethod::ATrous;
			DenoiseIterations = FMath::Clamp(Settings->DenoiseIterations, 1, 6);
		}
		else if (Preset == ERRFGIDenoisePreset::QualityNLM)
		{
			Method = ERRFGIDenoiseMethod::NonLocalMeans;
			DenoiseIterations = 1;
			DenoiseSigmaRange = 0.12f;
			DenoiseSearchRadius = 3;
			DenoisePatchRadius = 1;
		}
		else if (Preset == ERRFGIDenoisePreset::SmoothWavelet)
		{
			Method = ERRFGIDenoiseMethod::Wavelet;
			DenoiseIterations = FMath::Clamp(Settings->DenoiseIterations, 1, 6);
			DenoiseWaveletThreshold = 0.07f;
		}
		DenoiseMethod = static_cast<uint32>(Method);
		if (Method == ERRFGIDenoiseMethod::Bilateral || Method == ERRFGIDenoiseMethod::NonLocalMeans)
		{
			DenoiseIterations = 1;
		}
	}
	TemporalAlpha = Settings ? Settings->TemporalAlpha : 0.12f;
	bContactCorrection = Settings ? Settings->bContactCorrection : true;
	bTemporalReconstruction = Settings ? Settings->bTemporalReconstruction : true;
	bApplyBakedShadows = false;
	bLumenSnapshot = false;
	bSkipPluginGi = false;
	if (InView.Family && InView.Family->Scene)
	{
		if (const UWorld* World = InView.Family->Scene->GetWorld())
		{
			bool bAnyLumenOn = false;
			bool bAnyLumenOff = false;
			bool bAnyFreeze = false;
			bool bAnySnapshot = false;
			if (const URRFGISubsystem* Subsystem = URRFGISubsystem::Get(World))
			{
				for (const TWeakObjectPtr<ARRFGIVolume>& WeakVolume : Subsystem->GetVolumes())
				{
					const ARRFGIVolume* Volume = WeakVolume.Get();
					if (!Volume || !Volume->bEnabled)
					{
						continue;
					}
					if (Volume->ResponseField && Volume->ResponseField->IsLumenSnapshot())
					{
						bAnySnapshot = true;
					}
					if (Volume->bLumen)
					{
						bAnyLumenOn = true;
						if (Volume->bFreezeInsideVolume)
						{
							bAnyFreeze = true;
						}
					}
					else
					{
						bAnyLumenOff = true;
					}
				}
			}
			bSkipPluginGi = bAnyLumenOn && !bAnyLumenOff && !bAnyFreeze && !bAnySnapshot;
		}
	}
	{
		static const IConsoleVariable* SgShadowQuality = IConsoleManager::Get().FindConsoleVariable(TEXT("sg.ShadowQuality"));
		static const IConsoleVariable* RShadowQuality = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ShadowQuality"));
		const int32 SgShadows = SgShadowQuality ? SgShadowQuality->GetInt() : 1;
		const int32 RShadows = RShadowQuality ? RShadowQuality->GetInt() : 1;
		bApplyBakedShadows = (SgShadows <= 0) || (RShadows <= 0);
	}
	bScreenSpaceGI = RRFGI::CVarSSGI.GetValueOnGameThread() != 0
		&& Settings && Settings->bScreenSpaceGI;
	ScreenSpaceGIStrength = Settings ? Settings->ScreenSpaceGIStrength : 0.7f;
	ScreenSpaceGIDistance = Settings ? Settings->ScreenSpaceGIDistance : 260.0f;
	bScreenSpaceShadows = RRFGI::CVarSSShadows.GetValueOnGameThread() != 0
		&& bApplyBakedShadows
		&& (Settings ? Settings->bScreenSpaceShadows : true);
	ScreenShadowStrength = 0.85f;
	ScreenShadowDistanceCm = 280.0f;
	bVRThickerScreenShadows = true;
	ShadowMode = 0;
	bRecaptureShadowsWhenLightsMove = false;
	if (bDenoise)
	{
		static const auto* PostProcessQuality = IConsoleManager::Get().FindConsoleVariable(TEXT("sg.PostProcessQuality"));
		static const auto* GiQuality = IConsoleManager::Get().FindConsoleVariable(TEXT("sg.GlobalIlluminationQuality"));
		const bool bLowest = (PostProcessQuality && PostProcessQuality->GetInt() <= 0)
			|| (GiQuality && GiQuality->GetInt() <= 0);
		if (bLowest)
		{
			DenoiseIterations = 1;
			DenoiseMethod = static_cast<uint32>(ERRFGIDenoiseMethod::Bilateral);
		}
	}
	bReplaceLumen = (Settings ? Settings->bReplaceLumen : true) && RRFGI::CVarReplaceLumen.GetValueOnGameThread() != 0;
	DebugMode = RRFGI::CVarVisualize.GetValueOnGameThread();
	if (Settings && Settings->Visualize > DebugMode)
	{
		DebugMode = Settings->Visualize;
	}

	GatherLightBasis(InView);
	GatherSceneLights(InView);

	bHasVolume = false;
	VolumeIrradiance.SafeRelease();
	VolumeVisibility.SafeRelease();
	DetailCount = 0;
	BlockCount = 0;
	RegionFadeCm = RRFGI_REGION_FADE_CM;
	VolumeIntensity = 1.0f;
	VolumeMixMode = 0;
	for (int32 i = 0; i < RRFGI_MAX_DETAIL_VOLUMES; ++i)
	{
		DetailIrradiance[i].SafeRelease();
		DetailVisibility[i].SafeRelease();
		DetailWorldMin[i] = FVector4f::Zero();
		DetailWorldSize[i] = FVector4f(1.0f, 1.0f, 1.0f, 0.0f);
		DetailDimensions[i] = FVector4f(8.0f, 8.0f, 8.0f, 0.0f);
	}
	for (int32 i = 0; i < RRFGI_MAX_BLOCK_VOLUMES; ++i)
	{
		BlockMin[i] = FVector4f::Zero();
		BlockMax[i] = FVector4f::Zero();
	}
	FilterStrength = 0.7f;
	RealtimeLightSoftness = 8.0f;
	BakedShadowStrength = 0.75f;
	BakedShadowBlur = 3.0f;
	ContactSoftness = 3.0f;
	Bounce1 = 0.45f;
	Bounce2 = 0.32f;
	Bounce3 = 0.18f;
	PreserveDirect = 0.82f;
	CompositeMode = 0;
	bRealtimeLightsEnabled = true;
	RealtimeLightRefreshId = 0;
	bAmbientEnable = false;
	bHasAmbientHDRI = 0;
	AmbientHDRI.SafeRelease();
	AmbientIntensity = 0.0f;

	const UWorld* World = InView.Family && InView.Family->Scene ? InView.Family->Scene->GetWorld() : nullptr;
	if (URRFGISubsystem* Subsystem = URRFGISubsystem::Get(World))
	{
		float BestAmbient = 0.0f;
		ARRFGIVolume* AmbientVolume = nullptr;
		ARRFGIVolume* SelectedParent = nullptr;
		FBox SelectedParentBox(ForceInit);
		const FVector ViewOrigin = InView.ViewMatrices.GetViewOrigin();
		float BestContainingSize = TNumericLimits<float>::Max();
		float BestNearDist = TNumericLimits<float>::Max();
		ARRFGIVolume* ContainingVolume = nullptr;
		ARRFGIVolume* NearestAny = nullptr;
		for (const TWeakObjectPtr<ARRFGIVolume>& WeakVolume : Subsystem->GetVolumes())
		{
			ARRFGIVolume* Volume = WeakVolume.Get();
			if (!Volume || !Volume->bEnabled)
			{
				continue;
			}

			const FBox ActorBox = Volume->GetBounds().GetBox();
			const float VolumeSize = ActorBox.GetVolume();
			if (VolumeSize >= BestAmbient)
			{
				BestAmbient = VolumeSize;
				AmbientVolume = Volume;
			}

			if (!Volume->ResponseField)
			{
				continue;
			}
			if (!Volume->ResponseField->HasGpuData() && Volume->ResponseField->HasSavedBake())
			{
				Volume->ResponseField->RestoreGpuFromSaved();
			}
			if (!Volume->ResponseField->HasGpuData())
			{
				continue;
			}
			if (!Volume->ResponseField->IrradianceVolumeRHI.IsValid()
				|| !Volume->ResponseField->VisibilityVolumeRHI.IsValid())
			{
				continue;
			}

			const FBox EvalBox = Volume->ResponseField->GetEvaluateBounds().IsValid
				? Volume->ResponseField->GetEvaluateBounds()
				: ActorBox;
			const float Dist = static_cast<float>(FVector::Dist(EvalBox.GetClosestPointTo(ViewOrigin), ViewOrigin));
			if (Dist < BestNearDist)
			{
				BestNearDist = Dist;
				NearestAny = Volume;
			}

			if (EvalBox.IsInsideOrOn(ViewOrigin))
			{
				const float Size = FMath::Max(static_cast<float>(EvalBox.GetVolume()), 1.0f);
				if (Size < BestContainingSize)
				{
					BestContainingSize = Size;
					ContainingVolume = Volume;
				}
			}
		}

		auto BindParent = [&](ARRFGIVolume* Volume)
		{
			bHasVolume = true;
			VolumeIrradiance = Volume->ResponseField->IrradianceVolumeRHI;
			VolumeVisibility = Volume->ResponseField->VisibilityVolumeRHI;
			const FBox Box = Volume->ResponseField->GetEvaluateBounds();
			VolumeWorldMin = FVector3f(Box.Min);
			VolumeWorldSize = FVector3f(Box.Max - Box.Min);
			const FIntVector Dims = Volume->ResponseField->GetResolution();
			VolumeDimensions = FVector3f(
				static_cast<float>(FMath::Max(Dims.X, 1)),
				static_cast<float>(FMath::Max(Dims.Y, 1)),
				static_cast<float>(FMath::Max(Dims.Z, 1)));
			SelectedParent = Volume;
			SelectedParentBox = Box.IsValid ? Box : Volume->GetBounds().GetBox();
			FilterStrength = FMath::Clamp(Volume->FilterStrength, 0.0f, 1.0f);
			RealtimeLightSoftness = FMath::Clamp(Volume->RealtimeLightSoftness, 0.0f, 40.0f);
			BakedShadowStrength = FMath::Clamp(Volume->BakedShadowStrength, 0.0f, 1.0f);
			BakedShadowBlur = FMath::Clamp(Volume->BakedShadowBlur, 0.0f, 16.0f);
			ScreenShadowStrength = FMath::Clamp(Volume->ScreenShadowStrength, 0.0f, 1.0f);
			ScreenShadowDistanceCm = FMath::Clamp(Volume->ScreenShadowDistanceCm, 40.0f, 800.0f);
			bVRThickerScreenShadows = Volume->bVRThickerScreenShadows;
			ShadowMode = static_cast<uint32>(Volume->ShadowMode);
			bRecaptureShadowsWhenLightsMove = Volume->bRecaptureShadowsWhenLightsMove;
			if (Volume->ShadowMode == ERRFGIShadowMode::CachedWorldSpace)
			{
				bApplyBakedShadows = true;
				bContactCorrection = false;
				bTemporalReconstruction = false;
				// High: UE shadow maps cast — skip SS to avoid double shadows.
				// Lowest: no UE shadow maps — keep screen-space light shadows so
				// sun/lamps still shade furniture (Cached occupancy alone looks like flat GI).
				static const IConsoleVariable* SgQ = IConsoleManager::Get().FindConsoleVariable(TEXT("sg.ShadowQuality"));
				static const IConsoleVariable* RQ = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ShadowQuality"));
				const bool bEngineShadowsOff =
					(SgQ && SgQ->GetInt() <= 0) || (RQ && RQ->GetInt() <= 0);
				if (!bEngineShadowsOff)
				{
					bScreenSpaceShadows = false;
				}
				if (bRecaptureShadowsWhenLightsMove && Volume->ResponseField && Volume->ResponseField->HasGpuData()
					&& !Volume->ResponseField->IsLumenSnapshot())
				{
					if (SceneLightHash != PendingCachedLightHash)
					{
						PendingCachedLightHash = SceneLightHash;
						CachedLightStableFrames = 0;
					}
					else
					{
						++CachedLightStableFrames;
					}
					if (CachedLightStableFrames >= 8 && SceneLightHash != CachedShadowLightHash)
					{
						CachedShadowLightHash = SceneLightHash;
						Volume->CaptureFallbackField();
					}
				}
			}
			Bounce1 = FMath::Clamp(Volume->Bounce.First, 0.0f, 2.0f);
			Bounce2 = FMath::Clamp(Volume->Bounce.Second, 0.0f, 2.0f);
			Bounce3 = FMath::Clamp(Volume->Bounce.Third, 0.0f, 2.0f);
			PreserveDirect = FMath::Clamp(Volume->Bounce.PreserveDirect, 0.0f, 1.0f);
			CompositeMode = static_cast<uint32>(Volume->Bounce.Blend);
			bRealtimeLightsEnabled = Volume->bRealtimeLightsEnabled;
			RealtimeLightRefreshId = Volume->ResponseField->GetRealtimeLightRefreshId();
			if (bRealtimeLightsEnabled)
			{
				RealtimeLightRefreshId = HashCombine(RealtimeLightRefreshId, SceneLightHash);
			}
			VolumeIntensity = FMath::Max(Volume->IntensityScale, 0.0f);
			bLumenSnapshot = Volume->ResponseField && Volume->ResponseField->IsLumenSnapshot();
			VolumeMixMode = static_cast<uint32>(Volume->VolumeMix);
			if (bLumenSnapshot)
			{
				bRealtimeLightsEnabled = false;
			}
			RegionFadeCm = FMath::Clamp(Volume->BlendFadeCm, 40.0f, 400.0f);
			AmbientVolume = Volume;
		};

		if (ContainingVolume)
		{
			BindParent(ContainingVolume);
		}
		else if (NearestAny)
		{
			BindParent(NearestAny);
		}
		if (SelectedParent)
		{
			struct FOverrideCand
			{
				URRFGIVolumeComponent* Field = nullptr;
				float Score = 0.0f;
				float FadeCm = RRFGI_REGION_FADE_CM;
				float Intensity = 1.0f;
				float Kind = 0.0f;
			};
			auto BindOverride = [&](uint32 Index, const FOverrideCand& Cand)
			{
				URRFGIVolumeComponent* Field = Cand.Field;
				const FBox Box = Field->GetEvaluateBounds();
				const FIntVector Dims = Field->GetResolution();
				DetailIrradiance[Index] = Field->IrradianceVolumeRHI;
				DetailVisibility[Index] = Field->VisibilityVolumeRHI;
				DetailWorldMin[Index] = FVector4f(FVector3f(Box.Min), FMath::Max(Cand.FadeCm, 1.0f));
				DetailWorldSize[Index] = FVector4f(FVector3f(Box.Max - Box.Min), Cand.Kind);
				DetailDimensions[Index] = FVector4f(
					static_cast<float>(FMath::Max(Dims.X, 1)),
					static_cast<float>(FMath::Max(Dims.Y, 1)),
					static_cast<float>(FMath::Max(Dims.Z, 1)),
					FMath::Max(Cand.Intensity, 0.0f));
				if (Field->IsLumenSnapshot())
				{
					bLumenSnapshot = 1;
					bRealtimeLightsEnabled = false;
				}
				RealtimeLightRefreshId = HashCombine(RealtimeLightRefreshId, GetTypeHash(Box.Min));
			};
			auto FadeForOverlay = [](const FBox& Box, float UserFade)
			{
				const FVector Size = Box.GetSize();
				const float MinAxis = FMath::Min3(
					FMath::Abs(static_cast<float>(Size.X)),
					FMath::Abs(static_cast<float>(Size.Y)),
					FMath::Abs(static_cast<float>(Size.Z)));
				// Keep the fade as a thin rim so the mesh in the middle is 100% detail,
				// not a 50/50 mix with the parent (that looked like the volume did nothing).
				const float Rim = FMath::Clamp(MinAxis * 0.12f, 12.0f, 40.0f);
				return FMath::Clamp(FMath::Min(UserFade, Rim), 12.0f, 40.0f);
			};

			auto ScoreBox = [&](const FBox& Box) -> float
			{
				if (!Box.IsValid)
				{
					return TNumericLimits<float>::Max();
				}
				if (Box.IsInsideOrOn(ViewOrigin))
				{
					return -FMath::Max(static_cast<float>(Box.GetVolume()), 1.0f);
				}
				return static_cast<float>(FVector::Dist(Box.GetClosestPointTo(ViewOrigin), ViewOrigin));
			};

			TArray<FOverrideCand, TInlineAllocator<16>> Peers;
			TArray<FOverrideCand, TInlineAllocator<16>> Details;
			for (const TWeakObjectPtr<ARRFGIDetailVolume>& Weak : Subsystem->GetDetailVolumes())
			{
				ARRFGIDetailVolume* Detail = Weak.Get();
				if (!Detail || !Detail->bEnabled || !Detail->ResponseField)
				{
					continue;
				}
				if (!Detail->ResponseField->HasGpuData() && Detail->ResponseField->HasSavedBake())
				{
					Detail->ResponseField->RestoreGpuFromSaved();
				}
				if (!Detail->ResponseField->HasGpuData())
				{
					continue;
				}
				const FBox Box = Detail->GetRegionBounds();
				if (!Box.IsValid)
				{
					continue;
				}
				FOverrideCand Cand;
				Cand.Field = Detail->ResponseField;
				Cand.Score = ScoreBox(Box);
				Cand.FadeCm = FadeForOverlay(Box, Detail->BlendFadeCm);
				Cand.Intensity = FMath::Max(Detail->IntensityScale, 0.0f);
				Cand.Kind = 1.0f;
				Details.Add(Cand);
			}
			for (const TWeakObjectPtr<ARRFGIVolume>& WeakVolume : Subsystem->GetVolumes())
			{
				ARRFGIVolume* Volume = WeakVolume.Get();
				if (!Volume || Volume == SelectedParent || !Volume->bEnabled || !Volume->ResponseField)
				{
					continue;
				}
				if (!Volume->ResponseField->HasGpuData() && Volume->ResponseField->HasSavedBake())
				{
					Volume->ResponseField->RestoreGpuFromSaved();
				}
				if (!Volume->ResponseField->HasGpuData())
				{
					continue;
				}
				const FBox Box = Volume->ResponseField->GetEvaluateBounds();
				if (!Box.IsValid)
				{
					continue;
				}
				FOverrideCand Cand;
				Cand.Field = Volume->ResponseField;
				Cand.Score = ScoreBox(Box);
				Cand.FadeCm = FadeForOverlay(Box, Volume->BlendFadeCm);
				Cand.Intensity = FMath::Max(Volume->IntensityScale, 0.0f);
				Cand.Kind = 0.0f;
				Peers.Add(Cand);
			}
			auto ByNearer = [](const FOverrideCand& A, const FOverrideCand& B)
			{
				return A.Score < B.Score;
			};
			Peers.Sort(ByNearer);
			Details.Sort(ByNearer);

			TArray<FOverrideCand, TInlineAllocator<16>> Bound;
			for (const FOverrideCand& Detail : Details)
			{
				if (Bound.Num() >= RRFGI_MAX_DETAIL_VOLUMES)
				{
					break;
				}
				Bound.Add(Detail);
			}
			for (const FOverrideCand& Peer : Peers)
			{
				if (Bound.Num() >= RRFGI_MAX_DETAIL_VOLUMES)
				{
					break;
				}
				Bound.Add(Peer);
			}
			DetailCount = static_cast<uint32>(Bound.Num());
			for (uint32 i = 0; i < DetailCount; ++i)
			{
				BindOverride(i, Bound[i]);
			}

			FBox BlockQuery = SelectedParentBox;
			for (uint32 i = 0; i < DetailCount; ++i)
			{
				const FVector Min(DetailWorldMin[i].X, DetailWorldMin[i].Y, DetailWorldMin[i].Z);
				const FVector Size(DetailWorldSize[i].X, DetailWorldSize[i].Y, DetailWorldSize[i].Z);
				BlockQuery += FBox(Min, Min + Size);
			}
			TArray<FRRFGIBlockRegion> Blocks;
			RRFGICollectBlockRegions(World, BlockQuery, Blocks);
			BlockCount = static_cast<uint32>(FMath::Min(Blocks.Num(), RRFGI_MAX_BLOCK_VOLUMES));
			for (uint32 i = 0; i < BlockCount; ++i)
			{
				BlockMin[i] = FVector4f(FVector3f(Blocks[i].Bounds.Min), Blocks[i].FadeCm);
				BlockMax[i] = FVector4f(FVector3f(Blocks[i].Bounds.Max), Blocks[i].Amount);
				RealtimeLightRefreshId = HashCombine(RealtimeLightRefreshId, GetTypeHash(Blocks[i].Bounds.Min));
			}
		}

		if (AmbientVolume)
		{
			bContactCorrection = AmbientVolume->Contact.bEnable && (Settings ? Settings->bContactCorrection : true);
			ContactStrength = FMath::Clamp(AmbientVolume->Contact.Strength, 0.0f, 1.0f);
			ContactRadius = FMath::Clamp(AmbientVolume->Contact.RadiusCm, 8.0f, 250.0f);
			ContactFalloff = FMath::Clamp(AmbientVolume->Contact.Falloff, 0.25f, 4.0f);
			AOContrast = FMath::Clamp(AmbientVolume->Contact.Contrast, 0.5f, 3.0f);
			ContactSoftness = FMath::Clamp(AmbientVolume->Contact.Softness, 0.0f, 8.0f);
			if (ShadowMode == static_cast<uint32>(ERRFGIShadowMode::CachedWorldSpace))
			{
				bApplyBakedShadows = true;
				bContactCorrection = false;
				bTemporalReconstruction = false;
				static const IConsoleVariable* SgQ = IConsoleManager::Get().FindConsoleVariable(TEXT("sg.ShadowQuality"));
				static const IConsoleVariable* RQ = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ShadowQuality"));
				const bool bEngineShadowsOff =
					(SgQ && SgQ->GetInt() <= 0) || (RQ && RQ->GetInt() <= 0);
				if (!bEngineShadowsOff)
				{
					bScreenSpaceShadows = false;
				}
			}
		}

		if (AmbientVolume && AmbientVolume->Ambient.bEnable)
		{
			const FRRFGIAmbientSettings& Ambient = AmbientVolume->Ambient;
			bAmbientEnable = true;
			AmbientColor = FVector3f(Ambient.Color.R, Ambient.Color.G, Ambient.Color.B);
			AmbientIntensity = FMath::Max(Ambient.Intensity, 0.0f);
			AmbientExposure = Ambient.Exposure;
			AmbientContrast = FMath::Clamp(Ambient.Contrast, 0.0f, 2.0f);
			AmbientSaturation = FMath::Clamp(Ambient.Saturation, 0.0f, 2.0f);
			AmbientRotation = FMath::DegreesToRadians(Ambient.Rotation);
			AmbientShadowFill = FMath::Clamp(Ambient.ShadowFill, 0.0f, 1.0f);
			if (UTexture2D* HDRI = Ambient.HDRI)
			{
				HDRI->SetForceMipLevelsToBeResident(30.0f);
				if (FTextureResource* Resource = HDRI->GetResource())
				{
					AmbientHDRI = Resource->TextureRHI;
					bHasAmbientHDRI = AmbientHDRI.IsValid() ? 1u : 0u;
				}
			}
		}
	}

	const float FilterCVar = RRFGI::CVarFilter.GetValueOnGameThread();
	if (FilterCVar >= 0.0f)
	{
		FilterStrength = FMath::Clamp(FilterCVar, 0.0f, 1.0f);
	}

	PublishPassState(InView);
}

namespace
{
	uint64 RRFGIMakePassKey(const FSceneView& View)
	{
		if (View.State)
		{
			return reinterpret_cast<uint64>(View.State);
		}
		if (View.Family && View.Family->Scene)
		{
			return reinterpret_cast<uint64>(View.Family->Scene);
		}
		return 1;
	}

	bool RRFGIIsVRView(const FSceneView& View)
	{
		if (View.StereoViewIndex != INDEX_NONE || View.IsInstancedStereo())
		{
			return true;
		}
		if (GEngine && GEngine->XRSystem.IsValid())
		{
			UWorld* World = (View.Family && View.Family->Scene) ? View.Family->Scene->GetWorld() : nullptr;
			if (World)
			{
				return GEngine->XRSystem->IsHeadTrackingAllowedForWorld(*World);
			}
			return GEngine->XRSystem->IsHeadTrackingAllowed();
		}
		return false;
	}
}

FRRFGIViewExtension::FRRFGIPassState FRRFGIViewExtension::CapturePassState() const
{
	FRRFGIPassState P;
	P.bHasVolume = bHasVolume;
	P.VolumeIrradiance = VolumeIrradiance;
	P.VolumeVisibility = VolumeVisibility;
	P.DetailCount = DetailCount;
	P.BlockCount = BlockCount;
	P.RegionFadeCm = RegionFadeCm;
	P.VolumeIntensity = VolumeIntensity;
	P.VolumeMixMode = VolumeMixMode;
	for (int32 i = 0; i < RRFGI_MAX_DETAIL_VOLUMES; ++i)
	{
		P.DetailIrradiance[i] = DetailIrradiance[i];
		P.DetailVisibility[i] = DetailVisibility[i];
		P.DetailWorldMin[i] = DetailWorldMin[i];
		P.DetailWorldSize[i] = DetailWorldSize[i];
		P.DetailDimensions[i] = DetailDimensions[i];
	}
	for (int32 i = 0; i < RRFGI_MAX_BLOCK_VOLUMES; ++i)
	{
		P.BlockMin[i] = BlockMin[i];
		P.BlockMax[i] = BlockMax[i];
	}
	P.VolumeWorldMin = VolumeWorldMin;
	P.VolumeWorldSize = VolumeWorldSize;
	P.VolumeDimensions = VolumeDimensions;
	FMemory::Memcpy(P.LightBasis, LightBasis, sizeof(LightBasis));
	FMemory::Memcpy(P.LightPosRadius, LightPosRadius, sizeof(LightPosRadius));
	FMemory::Memcpy(P.LightColorSpot, LightColorSpot, sizeof(LightColorSpot));
	FMemory::Memcpy(P.LightDirType, LightDirType, sizeof(LightDirType));
	P.SceneLightCount = SceneLightCount;
	P.RealtimeLightRefreshId = RealtimeLightRefreshId;
	P.Intensity = Intensity;
	P.ContactRadius = ContactRadius;
	P.ContactFalloff = ContactFalloff;
	P.AOContrast = AOContrast;
	P.ContactStrength = ContactStrength;
	P.ContactSoftness = ContactSoftness;
	P.bDenoise = bDenoise;
	P.DenoiseIterations = DenoiseIterations;
	P.DenoiseMethod = DenoiseMethod;
	P.DenoiseStrength = DenoiseStrength;
	P.DenoiseSigmaSpatial = DenoiseSigmaSpatial;
	P.DenoiseSigmaRange = DenoiseSigmaRange;
	P.DenoiseSearchRadius = DenoiseSearchRadius;
	P.DenoisePatchRadius = DenoisePatchRadius;
	P.DenoiseWaveletThreshold = DenoiseWaveletThreshold;
	P.TemporalAlpha = TemporalAlpha;
	if (PostBakeWarmupFrames > 0)
	{
		P.TemporalAlpha = 1.0f;
		--PostBakeWarmupFrames;
	}
	P.bContactCorrection = bContactCorrection;
	P.bTemporalReconstruction = bTemporalReconstruction;
	P.bScreenSpaceGI = bScreenSpaceGI;
	P.ScreenSpaceGIStrength = ScreenSpaceGIStrength;
	P.ScreenSpaceGIDistance = ScreenSpaceGIDistance;
	P.bScreenSpaceShadows = bScreenSpaceShadows;
	P.ScreenShadowStrength = ScreenShadowStrength;
	P.ScreenShadowDistanceCm = ScreenShadowDistanceCm;
	P.bVRThickerScreenShadows = bVRThickerScreenShadows;
	P.ShadowMode = ShadowMode;
	P.bRecaptureShadowsWhenLightsMove = bRecaptureShadowsWhenLightsMove;
	P.FilterStrength = FilterStrength;
	P.RealtimeLightSoftness = RealtimeLightSoftness;
	P.BakedShadowStrength = BakedShadowStrength;
	P.BakedShadowBlur = BakedShadowBlur;
	P.bApplyBakedShadows = bApplyBakedShadows;
	P.bLumenSnapshot = bLumenSnapshot;
	P.Bounce1 = Bounce1;
	P.Bounce2 = Bounce2;
	P.Bounce3 = Bounce3;
	P.PreserveDirect = PreserveDirect;
	P.CompositeMode = CompositeMode;
	P.bRealtimeLightsEnabled = bRealtimeLightsEnabled;
	P.DebugMode = DebugMode;
	P.bAmbientEnable = bAmbientEnable;
	P.bHasAmbientHDRI = bHasAmbientHDRI;
	P.AmbientHDRI = AmbientHDRI;
	P.AmbientColor = AmbientColor;
	P.AmbientIntensity = AmbientIntensity;
	P.AmbientExposure = AmbientExposure;
	P.AmbientContrast = AmbientContrast;
	P.AmbientSaturation = AmbientSaturation;
	P.AmbientRotation = AmbientRotation;
	P.AmbientShadowFill = AmbientShadowFill;
	return P;
}

void FRRFGIViewExtension::PublishPassState(const FSceneView& InView)
{
	FRRFGIPassState Captured = CapturePassState();
	const uint64 Key = RRFGIMakePassKey(InView);
	FScopeLock Lock(&PassStateCS);
	PassByScene.Add(Key, MoveTemp(Captured));
}

void FRRFGIViewExtension::GatherLightBasis(const FSceneView& View)
{
	for (int32 i = 0; i < 16; ++i)
	{
		LightBasis[i] = FVector4f::Zero();
	}

	const UWorld* World = View.Family && View.Family->Scene ? View.Family->Scene->GetWorld() : nullptr;
	if (!World)
	{
		return;
	}

	const URRFGISettings* Settings = GetDefault<URRFGISettings>();
	if (Settings && !Settings->bUseSkyLight)
	{
		return;
	}

	auto ToBounce = [this](const FLinearColor& Direct, float Weight) -> FLinearColor
	{
		const float Luminance = FMath::Max(Direct.GetLuminance(), 0.0f);
		if (Luminance <= 1e-6f)
		{
			return FLinearColor::Black;
		}

		const float BounceFraction = bReplaceLumen ? 0.22f : 0.02f;
		const float MaxLum = bReplaceLumen ? 4.0f : 0.25f;
		FLinearColor Bounce = Direct * (BounceFraction * Weight);
		const float BounceLum = Bounce.GetLuminance();
		if (BounceLum > MaxLum)
		{
			Bounce *= MaxLum / BounceLum;
		}
		return Bounce;
	};

	auto Accumulate = [this, &ToBounce](const FVector3f& Direction, const FLinearColor& Color, float Weight)
	{
		const FVector3f Dir = Direction.GetSafeNormal();
		const FLinearColor Bounce = ToBounce(Color, Weight);
		for (int32 k = 0; k < 16; ++k)
		{
			const FVector3f Axis = RRFGI::BasisDirection(k, 16);
			const float Response = FMath::Max(0.0f, FVector3f::DotProduct(Dir, Axis));
			const FLinearColor Contribution = Bounce * Response;
			LightBasis[k] += FVector4f(Contribution.R, Contribution.G, Contribution.B, Response);
		}
	};

	for (TObjectIterator<USkyLightComponent> It; It; ++It)
	{
		USkyLightComponent* Sky = *It;
		if (!Sky || !Sky->IsRegistered() || Sky->GetWorld() != World || !Sky->IsVisible())
		{
			continue;
		}

		const FSHVectorRGB3 SkySH = Sky->GetIrradianceEnvironmentMap();
		const FLinearColor Fallback = Sky->GetLightColor() * FMath::Max(Sky->Intensity, 0.0f);
		bool bWroteLobe = false;
		for (int32 k = 0; k < 16; ++k)
		{
			const FVector3f Axis = RRFGI::BasisDirection(k, 16);
			FLinearColor Sample = Dot(SkySH, FSHVector3::SHBasisFunction(FVector(Axis)));
			if (Sample.GetLuminance() < 1e-4f)
			{
				Sample = Fallback * 0.2f;
			}
			Sample.R = FMath::Clamp(Sample.R, 0.0f, 8.0f) * 0.35f;
			Sample.G = FMath::Clamp(Sample.G, 0.0f, 8.0f) * 0.35f;
			Sample.B = FMath::Clamp(Sample.B, 0.0f, 8.0f) * 0.35f;
			LightBasis[k] += FVector4f(Sample.R, Sample.G, Sample.B, 1.0f);
			bWroteLobe = bWroteLobe || Sample.GetLuminance() > 1e-4f;
		}
		if (!bWroteLobe && Fallback.GetLuminance() > 1e-4f)
		{
			Accumulate(FVector3f::UpVector, Fallback, bReplaceLumen ? 1.0f : 0.25f);
		}
		break;
	}
}

void FRRFGIViewExtension::GatherSceneLights(const FSceneView& View)
{
	SceneLightCount = 0;
	for (int32 i = 0; i < 16; ++i)
	{
		LightPosRadius[i] = FVector4f::Zero();
		LightColorSpot[i] = FVector4f::Zero();
		LightDirType[i] = FVector4f::Zero();
	}

	const UWorld* World = View.Family && View.Family->Scene ? View.Family->Scene->GetWorld() : nullptr;
	if (!World)
	{
		return;
	}

	const URRFGISettings* Settings = GetDefault<URRFGISettings>();
	const int32 MaxLights = Settings ? FMath::Clamp(Settings->MaxDynamicLights, 1, 16) : 16;
	const float BounceScale = bReplaceLumen ? 0.18f : 0.03f;

	FRRFGIPackedLight Packed[16];
	SceneLightCount = static_cast<uint32>(RRFGIGatherSceneLights(World, Packed, MaxLights, BounceScale, true));
	SceneLightHash = HashCombine(GetTypeHash(SceneLightCount), GetTypeHash(BounceScale));
	for (uint32 i = 0; i < SceneLightCount; ++i)
	{
		LightPosRadius[i] = Packed[i].PosRadius;
		LightColorSpot[i] = Packed[i].ColorSpot;
		LightDirType[i] = Packed[i].DirType;
		SceneLightHash = HashCombine(SceneLightHash, GetTypeHash(Packed[i].PosRadius));
		SceneLightHash = HashCombine(SceneLightHash, GetTypeHash(Packed[i].ColorSpot));
		SceneLightHash = HashCombine(SceneLightHash, GetTypeHash(Packed[i].DirType));
	}
}

void FRRFGIViewExtension::PrePostProcessPass_RenderThread(
	FRDGBuilder& GraphBuilder,
	const FSceneView& View,
	const FPostProcessingInputs& Inputs)
{
	// GI is applied in BeforeDOF via SubscribeToPostProcessingPass so it still
	// reaches the viewport when Low scalability uses a different scene-color target.
	(void)GraphBuilder;
	(void)View;
	(void)Inputs;
}

void FRRFGIViewExtension::SubscribeToPostProcessingPass(
	EPostProcessingPass Pass,
	const FSceneView& InView,
	FPostProcessingPassDelegateArray& InOutPassCallbacks,
	bool bIsPassEnabled)
{
	if (Pass == EPostProcessingPass::BeforeDOF && bIsPassEnabled && !bSkipPluginGi)
	{
		InOutPassCallbacks.Add(FPostProcessingPassDelegate::CreateRaw(this, &FRRFGIViewExtension::AddGIToPostProcessChain));
	}
}

FScreenPassTexture FRRFGIViewExtension::AddGIToPostProcessChain(
	FRDGBuilder& GraphBuilder,
	const FSceneView& View,
	const FPostProcessMaterialInputs& Inputs)
{
	const FScreenPassTextureSlice SceneColorSlice = Inputs.GetInput(EPostProcessMaterialInput::SceneColor);
	if (!SceneColorSlice.IsValid())
	{
		return Inputs.ReturnUntouchedSceneColorForPostProcessing(GraphBuilder);
	}

	FScreenPassTexture SceneColor(SceneColorSlice);
	FScreenPassRenderTarget Output = Inputs.OverrideOutput;
	if (!Output.IsValid())
	{
		Output = FScreenPassRenderTarget(SceneColor.Texture, SceneColor.ViewRect, View.GetOverwriteLoadAction());
	}
	else
	{
		AddDrawTexturePass(GraphBuilder, View, SceneColorSlice, Output);
	}

	FRDGTextureRef SceneDepth = nullptr;
	FRDGTextureRef GBufferA = nullptr;
	FRDGTextureRef GBufferC = nullptr;
	if (View.bIsViewInfo)
	{
		const FViewInfo& ViewInfo = static_cast<const FViewInfo&>(View);
		const FSceneTextures& SceneTextures = ViewInfo.GetSceneTextures();
		SceneDepth = SceneTextures.Depth.Resolve ? SceneTextures.Depth.Resolve : SceneTextures.Depth.Target;
		if (HasBeenProduced(SceneTextures.GBufferA))
		{
			GBufferA = SceneTextures.GBufferA;
		}
		if (HasBeenProduced(SceneTextures.GBufferC))
		{
			GBufferC = SceneTextures.GBufferC;
		}
	}

	AddRRFGIPasses(GraphBuilder, View, Output.Texture, SceneDepth, GBufferA, GBufferC);
	return FScreenPassTexture(Output);
}

void FRRFGIViewExtension::AddRRFGIPasses(
	FRDGBuilder& GraphBuilder,
	const FSceneView& View,
	FRDGTextureRef SceneColor,
	FRDGTextureRef SceneDepth,
	FRDGTextureRef GBufferA,
	FRDGTextureRef GBufferC)
{
	const uint64 PassKey = RRFGIMakePassKey(View);
	FRRFGIPassState P;
	{
		FScopeLock Lock(&PassStateCS);
		if (const FRRFGIPassState* Found = PassByScene.Find(PassKey))
		{
			P = *Found;
		}
	}

	if (!View.bIsViewInfo || RRFGI::CVarEnable.GetValueOnRenderThread() == 0 || !P.bHasVolume)
	{
		return;
	}

	TShaderMapRef<FRRFGIEvaluateCS> EvaluateShaderCheck(GetGlobalShaderMap(View.GetFeatureLevel()));
	if (!EvaluateShaderCheck.IsValid())
	{
		static uint32 MissingShaderLog = 0;
		if ((++MissingShaderLog % 120) == 1)
		{
			UE_LOG(LogTemp, Warning, TEXT("RRF-GI: evaluate shader not ready (run r.RRFGI.RecompileShaders after switching to Lowest)."));
		}
		return;
	}

	if (!SceneColor || !SceneDepth)
	{
		return;
	}
	const FRDGSystemTextures& SystemTextures = FRDGSystemTextures::Get(GraphBuilder);
	if (!GBufferA)
	{
		GBufferA = SystemTextures.Black;
	}
	if (!GBufferC)
	{
		GBufferC = SystemTextures.Black;
	}

	static uint32 CompositeLog = 0;
	if ((++CompositeLog % 120) == 1)
	{
		UE_LOG(LogTemp, Display,
			TEXT("RRF-GI composite (BeforeDOF) intensity=%.2f volInt=%.2f dim=%.0f bakeSh=%d ssSh=%d lights=%u"),
			P.Intensity, P.VolumeIntensity, P.VolumeDimensions.X,
			P.bApplyBakedShadows ? 1 : 0,
			P.bScreenSpaceShadows ? 1 : 0,
			P.SceneLightCount);
	}

	const FIntPoint Extent = SceneColor->Desc.Extent;
	const FViewInfo& ViewInfo = static_cast<const FViewInfo&>(View);
	FIntRect ViewRect = ViewInfo.ViewRect;
	ViewRect.Clip(FIntRect(FIntPoint::ZeroValue, Extent));
	if (ViewRect.Width() < 8 || ViewRect.Height() < 8)
	{
		return;
	}
	const FVector2f InvTextureSize(1.0f / FMath::Max(Extent.X, 1), 1.0f / FMath::Max(Extent.Y, 1));
	const FVector2f ViewRectMin(static_cast<float>(ViewRect.Min.X), static_cast<float>(ViewRect.Min.Y));
	const FVector2f InvViewSize(
		1.0f / static_cast<float>(FMath::Max(ViewRect.Width(), 1)),
		1.0f / static_cast<float>(FMath::Max(ViewRect.Height(), 1)));
	const FMatrix44f ClipToTranslatedWorld(View.ViewMatrices.GetClipToTranslatedWorld());
	const FVector3f PreViewTranslation(View.ViewMatrices.GetPreViewTranslation());

	const FRDGTextureDesc IndirectDesc = FRDGTextureDesc::Create2D(
		Extent,
		PF_FloatRGBA,
		FClearValueBinding::Black,
		TexCreate_ShaderResource | TexCreate_UAV);

	FRDGTextureRef Indirect = GraphBuilder.CreateTexture(IndirectDesc, TEXT("RRFGI.Indirect"));
	FRDGTextureRef Contacted = GraphBuilder.CreateTexture(IndirectDesc, TEXT("RRFGI.Contact"));
	FRDGTextureRef TemporallyFiltered = GraphBuilder.CreateTexture(IndirectDesc, TEXT("RRFGI.Temporal"));

	FRDGTextureRef VolumeIrradianceRDG;
	FRDGTextureRef VolumeVisibilityRDG;
	if (P.bHasVolume && P.VolumeIrradiance.IsValid())
	{
		TCHAR IrrName[64];
		TCHAR VisName[64];
		FCString::Snprintf(IrrName, UE_ARRAY_COUNT(IrrName), TEXT("RRFGI.VolIrr.%p"), P.VolumeIrradiance.GetReference());
		FCString::Snprintf(VisName, UE_ARRAY_COUNT(VisName), TEXT("RRFGI.VolVis.%p"), P.VolumeVisibility.IsValid() ? P.VolumeVisibility.GetReference() : P.VolumeIrradiance.GetReference());
		VolumeIrradianceRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(P.VolumeIrradiance, IrrName));
		VolumeVisibilityRDG = P.VolumeVisibility.IsValid()
			? GraphBuilder.RegisterExternalTexture(CreateRenderTarget(P.VolumeVisibility, VisName))
			: VolumeIrradianceRDG;
	}
	else
	{
		const FRDGTextureDesc DummyDesc = FRDGTextureDesc::Create3D(
			FIntVector(1, 1, 1),
			PF_FloatRGBA,
			FClearValueBinding::Black,
			TexCreate_ShaderResource | TexCreate_UAV);
		VolumeIrradianceRDG = GraphBuilder.CreateTexture(DummyDesc, TEXT("RRFGI.DummyVolume"));
		AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(VolumeIrradianceRDG), FLinearColor::Black);
		VolumeVisibilityRDG = VolumeIrradianceRDG;
	}

	{
		FRRFGIEvaluateCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIEvaluateCS::FParameters>();
		Parameters->SceneDepthTexture = SceneDepth;
		Parameters->SceneNormalTexture = GBufferA;
		Parameters->SceneBaseColorTexture = GBufferC;
		Parameters->IrradianceVolume = VolumeIrradianceRDG;
		Parameters->VisibilityVolume = VolumeVisibilityRDG;
		auto BindDetail = [&](int32 Index, FRDGTextureRef& OutIrr, FRDGTextureRef& OutVis)
		{
			if (Index < static_cast<int32>(P.DetailCount) && P.DetailIrradiance[Index].IsValid())
			{
				TCHAR IrrName[64];
				TCHAR VisName[64];
				FCString::Snprintf(IrrName, UE_ARRAY_COUNT(IrrName), TEXT("RRFGI.DetIrr.%d.%p"), Index, P.DetailIrradiance[Index].GetReference());
				FCString::Snprintf(VisName, UE_ARRAY_COUNT(VisName), TEXT("RRFGI.DetVis.%d.%p"), Index, P.DetailVisibility[Index].IsValid() ? P.DetailVisibility[Index].GetReference() : P.DetailIrradiance[Index].GetReference());
				OutIrr = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(P.DetailIrradiance[Index], IrrName));
				OutVis = P.DetailVisibility[Index].IsValid()
					? GraphBuilder.RegisterExternalTexture(CreateRenderTarget(P.DetailVisibility[Index], VisName))
					: OutIrr;
			}
			else
			{
				OutIrr = VolumeIrradianceRDG;
				OutVis = VolumeVisibilityRDG;
			}
		};
		FRDGTextureRef DetIrr[8];
		FRDGTextureRef DetVis[8];
		for (int32 Slot = 0; Slot < 8; ++Slot)
		{
			BindDetail(Slot, DetIrr[Slot], DetVis[Slot]);
		}
		Parameters->DetailIrradiance0 = DetIrr[0];
		Parameters->DetailVisibility0 = DetVis[0];
		Parameters->DetailIrradiance1 = DetIrr[1];
		Parameters->DetailVisibility1 = DetVis[1];
		Parameters->DetailIrradiance2 = DetIrr[2];
		Parameters->DetailVisibility2 = DetVis[2];
		Parameters->DetailIrradiance3 = DetIrr[3];
		Parameters->DetailVisibility3 = DetVis[3];
		Parameters->DetailIrradiance4 = DetIrr[4];
		Parameters->DetailVisibility4 = DetVis[4];
		Parameters->DetailIrradiance5 = DetIrr[5];
		Parameters->DetailVisibility5 = DetVis[5];
		Parameters->DetailIrradiance6 = DetIrr[6];
		Parameters->DetailVisibility6 = DetVis[6];
		Parameters->DetailIrradiance7 = DetIrr[7];
		Parameters->DetailVisibility7 = DetVis[7];
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->LinearClampSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->OutIndirect = GraphBuilder.CreateUAV(Indirect);
		for (int32 i = 0; i < 16; ++i)
		{
			Parameters->LightBasis[i] = P.LightBasis[i];
			Parameters->LightPosRadius[i] = P.LightPosRadius[i];
			Parameters->LightColorSpot[i] = P.LightColorSpot[i];
			Parameters->LightDirType[i] = P.LightDirType[i];
		}
		Parameters->ClipToTranslatedWorld = ClipToTranslatedWorld;
		Parameters->PreViewTranslation = PreViewTranslation;
		Parameters->CameraWorldPos = FVector3f(View.ViewMatrices.GetViewOrigin());
		Parameters->VolumeWorldMin = P.VolumeWorldMin;
		Parameters->VolumeWorldSize = FVector3f(
			FMath::Max(P.VolumeWorldSize.X, 1.0f),
			FMath::Max(P.VolumeWorldSize.Y, 1.0f),
			FMath::Max(P.VolumeWorldSize.Z, 1.0f));
		Parameters->VolumeDimensions = P.VolumeDimensions;
		Parameters->InvTextureSize = InvTextureSize;
		Parameters->ViewRectMin = ViewRectMin;
		Parameters->InvViewSize = InvViewSize;
		Parameters->TextureSize = Extent;
		Parameters->bHasVolume = P.bHasVolume ? 1u : 0u;
		Parameters->LightCount = P.SceneLightCount;
		Parameters->bRealtimeLightsEnabled = P.bRealtimeLightsEnabled ? 1u : 0u;
		Parameters->RealtimeLightSoftness = P.RealtimeLightSoftness;
		Parameters->FilterStrength = P.FilterStrength;
		if (P.bHasAmbientHDRI && P.AmbientHDRI.IsValid())
		{
			TCHAR HdriName[64];
			FCString::Snprintf(HdriName, UE_ARRAY_COUNT(HdriName), TEXT("RRFGI.AmbientHDRI.%p"), P.AmbientHDRI.GetReference());
			Parameters->AmbientHDRI = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(P.AmbientHDRI, HdriName));
			Parameters->bHasAmbientHDRI = 1u;
		}
		else
		{
			const FRDGTextureDesc DummyHdriDesc = FRDGTextureDesc::Create2D(
				FIntPoint(1, 1),
				PF_FloatRGBA,
				FClearValueBinding::White,
				TexCreate_ShaderResource | TexCreate_UAV);
			FRDGTextureRef DummyHDRI = GraphBuilder.CreateTexture(DummyHdriDesc, TEXT("RRFGI.DummyHDRI"));
			AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(DummyHDRI), FLinearColor::White);
			Parameters->AmbientHDRI = DummyHDRI;
			Parameters->bHasAmbientHDRI = 0u;
		}
		Parameters->AmbientSampler = TStaticSamplerState<SF_Bilinear, AM_Wrap, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->bAmbientEnable = P.bAmbientEnable ? 1u : 0u;
		Parameters->AmbientColor = P.AmbientColor;
		Parameters->AmbientIntensity = P.AmbientIntensity;
		Parameters->AmbientExposure = P.AmbientExposure;
		Parameters->AmbientContrast = P.AmbientContrast;
		Parameters->AmbientSaturation = P.AmbientSaturation;
		Parameters->AmbientRotation = P.AmbientRotation;
		Parameters->AmbientShadowFill = P.AmbientShadowFill;
		for (int32 i = 0; i < RRFGI_MAX_DETAIL_VOLUMES; ++i)
		{
			Parameters->DetailWorldMin[i] = P.DetailWorldMin[i];
			Parameters->DetailWorldSize[i] = FVector4f(
				FMath::Max(P.DetailWorldSize[i].X, 1.0f),
				FMath::Max(P.DetailWorldSize[i].Y, 1.0f),
				FMath::Max(P.DetailWorldSize[i].Z, 1.0f),
				P.DetailWorldSize[i].W);
			Parameters->DetailDimensions[i] = P.DetailDimensions[i];
		}
		Parameters->DetailCount = P.DetailCount;
		for (int32 i = 0; i < RRFGI_MAX_BLOCK_VOLUMES; ++i)
		{
			Parameters->BlockMin[i] = P.BlockMin[i];
			Parameters->BlockMax[i] = P.BlockMax[i];
		}
		Parameters->BlockCount = P.BlockCount;
		Parameters->RegionFadeCm = P.RegionFadeCm;
		Parameters->VolumeIntensity = P.VolumeIntensity;
		Parameters->bLumenSnapshot = P.bLumenSnapshot ? 1u : 0u;
		Parameters->VolumeMixMode = P.VolumeMixMode;

		TShaderMapRef<FRRFGIEvaluateCS> ComputeShader(GetGlobalShaderMap(View.GetFeatureLevel()));
		FComputeShaderUtils::AddPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.Evaluate"),
			ComputeShader,
			Parameters,
			FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));
	}

	FRDGTextureRef AfterField = Indirect;
	if (P.bScreenSpaceGI)
	{
		FRDGTextureRef ScreenMixed = GraphBuilder.CreateTexture(IndirectDesc, TEXT("RRFGI.ScreenGI"));
		FRRFGIScreenGICS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIScreenGICS::FParameters>();
		Parameters->SceneDepthTexture = SceneDepth;
		Parameters->SceneNormalTexture = GBufferA;
		Parameters->SceneColorTexture = SceneColor;
		Parameters->IndirectTexture = Indirect;
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->LinearClampSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->OutIndirect = GraphBuilder.CreateUAV(ScreenMixed);
		Parameters->ClipToTranslatedWorld = ClipToTranslatedWorld;
		Parameters->TranslatedWorldToClip = FMatrix44f(View.ViewMatrices.GetTranslatedWorldToClip());
		Parameters->PreViewTranslation = PreViewTranslation;
		Parameters->CameraWorldPos = FVector3f(View.ViewMatrices.GetViewOrigin());
		Parameters->InvTextureSize = InvTextureSize;
		Parameters->ViewRectMin = ViewRectMin;
		Parameters->InvViewSize = InvViewSize;
		Parameters->ViewSize = FVector2f(static_cast<float>(ViewRect.Width()), static_cast<float>(ViewRect.Height()));
		Parameters->TextureSize = Extent;
		Parameters->Strength = P.ScreenSpaceGIStrength;
		Parameters->MaxDistance = FMath::Clamp(P.ScreenSpaceGIDistance, 40.0f, 600.0f);

		TShaderMapRef<FRRFGIScreenGICS> ComputeShader(GetGlobalShaderMap(View.GetFeatureLevel()));
		FComputeShaderUtils::AddPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.ScreenGI"),
			ComputeShader,
			Parameters,
			FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));
		AfterField = ScreenMixed;
	}

	FRDGTextureRef AfterContact = AfterField;
	if (P.bContactCorrection)
	{
		FRRFGIContactCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIContactCS::FParameters>();
		Parameters->SceneDepthTexture = SceneDepth;
		Parameters->SceneNormalTexture = GBufferA;
		Parameters->IndirectTexture = AfterField;
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->OutIndirect = GraphBuilder.CreateUAV(Contacted);
		Parameters->ClipToTranslatedWorld = ClipToTranslatedWorld;
		Parameters->PreViewTranslation = PreViewTranslation;
		Parameters->CameraWorldPos = FVector3f(View.ViewMatrices.GetViewOrigin());
		Parameters->InvTextureSize = InvTextureSize;
		Parameters->ViewRectMin = ViewRectMin;
		Parameters->InvViewSize = InvViewSize;
		Parameters->TextureSize = Extent;
		Parameters->ContactRadius = P.ContactRadius;
		Parameters->ContactFalloff = P.ContactFalloff;
		Parameters->AOContrast = P.AOContrast;
		Parameters->ContactSoftness = P.ContactSoftness;
		Parameters->bLumenSnapshot = P.bLumenSnapshot ? 1u : 0u;

		TShaderMapRef<FRRFGIContactCS> ComputeShader(GetGlobalShaderMap(View.GetFeatureLevel()));
		FComputeShaderUtils::AddPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.Contact"),
			ComputeShader,
			Parameters,
			FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));
		AfterContact = Contacted;
	}

	FRDGTextureRef ScreenShadow = GraphBuilder.CreateTexture(
		FRDGTextureDesc::Create2D(
			FIntPoint(1, 1),
			PF_R16F,
			FClearValueBinding::White,
			TexCreate_ShaderResource | TexCreate_UAV),
		TEXT("RRFGI.ScreenShadowOff"));
	AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(ScreenShadow), FLinearColor::White);
	TSharedPtr<FHistory>& HistorySlot = HistoryByScene.FindOrAdd(PassKey);
	if (!HistorySlot.IsValid())
	{
		HistorySlot = MakeShared<FHistory>();
	}
	if (P.bScreenSpaceShadows)
	{
		const FRDGTextureDesc ShadowDesc = FRDGTextureDesc::Create2D(
			Extent,
			PF_R16F,
			FClearValueBinding::White,
			TexCreate_ShaderResource | TexCreate_UAV);
		ScreenShadow = GraphBuilder.CreateTexture(ShadowDesc, TEXT("RRFGI.ScreenShadow"));
		FRRFGIScreenShadowCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIScreenShadowCS::FParameters>();
		Parameters->SceneDepthTexture = SceneDepth;
		Parameters->SceneNormalTexture = GBufferA;
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->OutShadow = GraphBuilder.CreateUAV(ScreenShadow);
		for (int32 i = 0; i < 16; ++i)
		{
			Parameters->LightPosRadius[i] = P.LightPosRadius[i];
			Parameters->LightColorSpot[i] = P.LightColorSpot[i];
			Parameters->LightDirType[i] = P.LightDirType[i];
		}
		Parameters->ClipToTranslatedWorld = ClipToTranslatedWorld;
		Parameters->TranslatedWorldToClip = FMatrix44f(View.ViewMatrices.GetTranslatedWorldToClip());
		Parameters->PreViewTranslation = PreViewTranslation;
		Parameters->CameraWorldPos = FVector3f(View.ViewMatrices.GetViewOrigin());
		Parameters->InvTextureSize = InvTextureSize;
		Parameters->ViewRectMin = ViewRectMin;
		Parameters->InvViewSize = InvViewSize;
		Parameters->ViewSize = FVector2f(static_cast<float>(ViewRect.Width()), static_cast<float>(ViewRect.Height()));
		Parameters->TextureSize = Extent;
		Parameters->LightCount = P.SceneLightCount;
		Parameters->MaxDistance = FMath::Clamp(P.ScreenShadowDistanceCm, 40.0f, 800.0f);
		const bool bVRThicker = P.bVRThickerScreenShadows && RRFGIIsVRView(View);
		Parameters->Thickness = bVRThicker ? 32.0f : 14.0f;
		if (bVRThicker)
		{
			Parameters->MaxDistance = FMath::Clamp(P.ScreenShadowDistanceCm * 0.9f, 40.0f, 800.0f);
		}
		const bool bShadowHistoryOk =
			HistorySlot->Shadow.IsValid()
			&& HistorySlot->Extent == Extent
			&& HistorySlot->ViewRect == ViewRect;
		Parameters->HistoryShadow = bShadowHistoryOk
			? GraphBuilder.RegisterExternalTexture(HistorySlot->Shadow, TEXT("RRFGI.ShadowHistory"))
			: SystemTextures.White;
		Parameters->LinearClampSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->PrevTranslatedWorldToClip = FMatrix44f(ViewInfo.PrevViewInfo.ViewMatrices.GetTranslatedWorldToClip());
		Parameters->PrevPreViewTranslation = FVector3f(ViewInfo.PrevViewInfo.ViewMatrices.GetPreViewTranslation());
		Parameters->bValidHistory = bShadowHistoryOk ? 1u : 0u;
		TShaderMapRef<FRRFGIScreenShadowCS> ComputeShader(GetGlobalShaderMap(View.GetFeatureLevel()));
		FComputeShaderUtils::AddPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.ScreenShadow"),
			ComputeShader,
			Parameters,
			FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));
		GraphBuilder.QueueTextureExtraction(ScreenShadow, &HistorySlot->Shadow);
	}

	FRDGTextureRef AfterDenoise = AfterContact;
	if (P.bDenoise)
	{
		FRDGTextureRef Ping = AfterContact;
		const int32 Iterations = P.DenoiseIterations;
		for (int32 Iteration = 0; Iteration < Iterations; ++Iteration)
		{
			FRDGTextureRef Pong = GraphBuilder.CreateTexture(IndirectDesc, TEXT("RRFGI.Denoise"));
			FRRFGIDenoiseCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIDenoiseCS::FParameters>();
			Parameters->SceneDepthTexture = SceneDepth;
			Parameters->SceneNormalTexture = GBufferA;
			Parameters->IndirectTexture = Ping;
			Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
			Parameters->OutIndirect = GraphBuilder.CreateUAV(Pong);
			Parameters->ClipToTranslatedWorld = ClipToTranslatedWorld;
			Parameters->PreViewTranslation = PreViewTranslation;
			Parameters->InvTextureSize = InvTextureSize;
			Parameters->ViewRectMin = ViewRectMin;
			Parameters->InvViewSize = InvViewSize;
			Parameters->TextureSize = Extent;
			Parameters->Step = 1 << Iteration;
			Parameters->PhiNormal = 12.0f;
			Parameters->PhiDepth = 1.25f;
			Parameters->PhiColor = 1.8f;
			Parameters->CameraWorldPos = FVector3f(View.ViewMatrices.GetViewOrigin());
			Parameters->DenoiseMethod = P.DenoiseMethod;
			Parameters->SigmaSpatial = P.DenoiseSigmaSpatial;
			Parameters->SigmaRange = P.DenoiseSigmaRange;
			Parameters->SearchRadius = P.DenoiseSearchRadius;
			Parameters->PatchRadius = P.DenoisePatchRadius;
			Parameters->WaveletThreshold = P.DenoiseWaveletThreshold;
			Parameters->Strength = P.DenoiseStrength;

			TShaderMapRef<FRRFGIDenoiseCS> ComputeShader(GetGlobalShaderMap(View.GetFeatureLevel()));
			FComputeShaderUtils::AddPass(
				GraphBuilder,
				RDG_EVENT_NAME("RRFGI.Denoise %d m%d", 1 << Iteration, P.DenoiseMethod),
				ComputeShader,
				Parameters,
				FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));
			Ping = Pong;
		}
		AfterDenoise = Ping;
	}

	FRDGTextureRef AfterCleanup = AfterDenoise;
	{
		const float VoxelCm = FMath::Max3(
			P.VolumeWorldSize.X / FMath::Max(P.VolumeDimensions.X, 1.0f),
			P.VolumeWorldSize.Y / FMath::Max(P.VolumeDimensions.Y, 1.0f),
			P.VolumeWorldSize.Z / FMath::Max(P.VolumeDimensions.Z, 1.0f));
		FRDGTextureRef Cleaned = GraphBuilder.CreateTexture(IndirectDesc, TEXT("RRFGI.Cleanup"));
		FRRFGICleanupCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGICleanupCS::FParameters>();
		Parameters->SceneDepthTexture = SceneDepth;
		Parameters->SceneNormalTexture = GBufferA;
		Parameters->IndirectTexture = AfterDenoise;
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->OutIndirect = GraphBuilder.CreateUAV(Cleaned);
		Parameters->ClipToTranslatedWorld = ClipToTranslatedWorld;
		Parameters->PreViewTranslation = PreViewTranslation;
		Parameters->CameraWorldPos = FVector3f(View.ViewMatrices.GetViewOrigin());
		Parameters->InvTextureSize = InvTextureSize;
		Parameters->ViewRectMin = ViewRectMin;
		Parameters->InvViewSize = InvViewSize;
		Parameters->TextureSize = Extent;
		Parameters->VoxelCm = FMath::Max(VoxelCm, 4.0f);
		Parameters->FilterStrength = P.FilterStrength;
		Parameters->bLumenSnapshot = P.bLumenSnapshot ? 1u : 0u;
		TShaderMapRef<FRRFGICleanupCS> ComputeShader(GetGlobalShaderMap(View.GetFeatureLevel()));
		FComputeShaderUtils::AddPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.Cleanup"),
			ComputeShader,
			Parameters,
			FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));
		AfterCleanup = Cleaned;
	}

	FRDGTextureRef FinalIndirect = AfterCleanup;
	if (P.bTemporalReconstruction)
	{
		FHistory& History = *HistorySlot;

		FRDGTextureRef HistoryIndirectRDG = AfterCleanup;
		uint32 bValidHistory = 0;
		const uint64 WorldId = View.Family && View.Family->Scene && View.Family->Scene->GetWorld()
			? reinterpret_cast<uint64>(View.Family->Scene->GetWorld())
			: 0;
		const uint64 VolumeSetHash = [&P]()
		{
			uint32 Hash = GetTypeHash(P.VolumeIrradiance.GetReference());
			Hash = HashCombine(Hash, P.DetailCount);
			for (uint32 i = 0; i < P.DetailCount; ++i)
			{
				Hash = HashCombine(Hash, GetTypeHash(P.DetailIrradiance[i].GetReference()));
			}
			return static_cast<uint64>(Hash);
		}();
		const bool bHistoryMatches =
			History.Texture.IsValid()
			&& History.Extent == Extent
			&& History.ViewRect == ViewRect
			&& History.WorldId == WorldId
			&& History.VolumePtr == VolumeSetHash
			&& History.RealtimeLightRefreshId == P.RealtimeLightRefreshId;

		if (bHistoryMatches)
		{
			HistoryIndirectRDG = GraphBuilder.RegisterExternalTexture(History.Texture);
			bValidHistory = 1;
		}

		FRRFGITemporalCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGITemporalCS::FParameters>();
		Parameters->CurrentIndirect = AfterCleanup;
		Parameters->HistoryIndirect = HistoryIndirectRDG;
		Parameters->SceneDepthTexture = SceneDepth;
		Parameters->LinearClampSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->OutIndirect = GraphBuilder.CreateUAV(TemporallyFiltered);
		Parameters->ClipToTranslatedWorld = ClipToTranslatedWorld;
		Parameters->PrevTranslatedWorldToClip = FMatrix44f(ViewInfo.PrevViewInfo.ViewMatrices.GetTranslatedWorldToClip());
		Parameters->PrevPreViewTranslation = FVector3f(ViewInfo.PrevViewInfo.ViewMatrices.GetPreViewTranslation());
		Parameters->PreViewTranslation = PreViewTranslation;
		Parameters->InvTextureSize = InvTextureSize;
		Parameters->ViewRectMin = ViewRectMin;
		Parameters->InvViewSize = InvViewSize;
		Parameters->ViewSize = FVector2f(static_cast<float>(ViewRect.Width()), static_cast<float>(ViewRect.Height()));
		Parameters->TextureSize = Extent;
		Parameters->TemporalAlpha = P.TemporalAlpha;
		Parameters->bValidHistory = bValidHistory;

		TShaderMapRef<FRRFGITemporalCS> ComputeShader(GetGlobalShaderMap(View.GetFeatureLevel()));
		FComputeShaderUtils::AddPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.Temporal"),
			ComputeShader,
			Parameters,
			FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));

		FinalIndirect = TemporallyFiltered;
		GraphBuilder.QueueTextureExtraction(TemporallyFiltered, &History.Texture);
		History.Extent = Extent;
		History.ViewRect = ViewRect;
		History.WorldId = WorldId;
		History.VolumePtr = VolumeSetHash;
		History.RealtimeLightRefreshId = P.RealtimeLightRefreshId;
		History.VolumeMin = P.VolumeWorldMin;
		History.VolumeSize = P.VolumeWorldSize;
	}

	{
		FRDGTextureRef SceneColorCopy = GraphBuilder.CreateTexture(SceneColor->Desc, TEXT("RRFGI.SceneColorCopy"));
		AddCopyTexturePass(GraphBuilder, SceneColor, SceneColorCopy);

		FRRFGICompositePS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGICompositePS::FParameters>();
		Parameters->SceneColorTexture = SceneColorCopy;
		Parameters->SceneBaseColorTexture = GBufferC;
		Parameters->SceneDepthTexture = SceneDepth;
		Parameters->IndirectTexture = FinalIndirect;
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->Intensity = P.DebugMode != 0 ? 1.0f : P.Intensity;
		Parameters->ContactStrength = P.bContactCorrection ? P.ContactStrength : 0.0f;
		Parameters->Bounce1 = P.Bounce1;
		Parameters->Bounce2 = P.Bounce2;
		Parameters->Bounce3 = P.Bounce3;
		Parameters->PreserveDirect = P.PreserveDirect;
		Parameters->ShadowSoftness = P.bApplyBakedShadows ? 0.0f : P.RealtimeLightSoftness;
		Parameters->BakedShadowStrength = P.BakedShadowStrength;
		Parameters->BakedShadowBlur = P.BakedShadowBlur;
		Parameters->InvTextureSize = InvTextureSize;
		Parameters->CompositeMode = P.CompositeMode;
		Parameters->DebugMode = static_cast<uint32>(FMath::Clamp(P.DebugMode, 0, 5));
		Parameters->bHasVolume = P.bHasVolume ? 1u : 0u;
		Parameters->bApplyBakedShadows = P.bApplyBakedShadows ? 1u : 0u;
		// Occupancy must stay the evaluate LightVis, not contact/temporal AO.
		// Using FinalIndirect.a here painted temporally-smeared screen AO onto every wall.
		Parameters->OccupancyTexture = AfterField;
		Parameters->ScreenShadowTexture = ScreenShadow;
		Parameters->ScreenShadowStrength = P.ScreenShadowStrength;
		Parameters->bApplyScreenShadows = P.bScreenSpaceShadows ? 1u : 0u;
		Parameters->bLumenSnapshot = P.bLumenSnapshot ? 1u : 0u;
		Parameters->RenderTargets[0] = FRenderTargetBinding(SceneColor, ERenderTargetLoadAction::ELoad);

		FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(View.GetFeatureLevel());
		TShaderMapRef<FScreenPassVS> VertexShader(ShaderMap);
		TShaderMapRef<FRRFGICompositePS> PixelShader(ShaderMap);
		const FScreenPassTextureViewport Viewport(SceneColor, ViewRect);
		FRHIBlendState* BlendState = TStaticBlendState<CW_RGB>::GetRHI();

		AddDrawScreenPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.Composite"),
			FScreenPassViewInfo(View),
			Viewport,
			Viewport,
			VertexShader,
			PixelShader,
			BlendState,
			Parameters);
	}
}

