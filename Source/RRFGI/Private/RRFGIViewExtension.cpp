#include "RRFGIViewExtension.h"
#include "RRFGIShaders.h"
#include "RRFGISettings.h"
#include "RRFGISubsystem.h"
#include "RRFGIVolume.h"
#include "RRFGIVolumeComponent.h"
#include "RRFGISceneLights.h"

#include "SceneView.h"
#include "SceneTexturesConfig.h"
#include "PostProcess/PostProcessInputs.h"
#include "ScreenPass.h"
#include "RenderTargetPool.h"
#include "RenderGraphUtils.h"
#include "GlobalShader.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "UObject/UObjectIterator.h"
#include "Components/SkyLightComponent.h"
#include "ShowFlags.h"
#include "Engine/Scene.h"
#include "Engine/EngineTypes.h"
#include "Math/SHMath.h"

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
		TEXT("Edge-aware A-trous GI denoise (0/1). Smooths Monte Carlo splotches at runtime."),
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
	return RRFGI::CVarEnable.GetValueOnAnyThread() != 0;
}

void FRRFGIViewExtension::ApplyLumenOverride(FSceneViewFamily& InViewFamily, FSceneView* InView) const
{
	const URRFGISettings* Settings = GetDefault<URRFGISettings>();
	const bool bReplace =
		(Settings ? Settings->bReplaceLumen : true) &&
		RRFGI::CVarReplaceLumen.GetValueOnGameThread() != 0;

	if (!bReplace)
	{
		return;
	}

	InViewFamily.EngineShowFlags.SetLumenGlobalIllumination(false);
	InViewFamily.EngineShowFlags.SetLumenReflections(false);

	const bool bOverrideSky =
		(Settings ? Settings->bOverrideSkyLight : true) &&
		RRFGI::CVarOverrideSkyLight.GetValueOnGameThread() != 0;
	if (bOverrideSky)
	{
		InViewFamily.EngineShowFlags.SetSkyLighting(false);
		InViewFamily.EngineShowFlags.SetReflectionEnvironment(false);
	}

	if (InView)
	{
		InView->FinalPostProcessSettings.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::Plugin;
		InView->FinalPostProcessSettings.ReflectionMethod = EReflectionMethod::ScreenSpace;
	}
}

void FRRFGIViewExtension::SetupViewFamily(FSceneViewFamily& InViewFamily)
{
	ApplyLumenOverride(InViewFamily, nullptr);
}

void FRRFGIViewExtension::SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView)
{
	ApplyLumenOverride(InViewFamily, &InView);

	const URRFGISettings* Settings = GetDefault<URRFGISettings>();
	Intensity = Settings ? Settings->Intensity * RRFGI::CVarIntensity.GetValueOnGameThread() : 1.0f;
	ContactRadius = Settings ? Settings->ContactRadius : 1.0f;
	AOContrast = Settings ? Settings->AOContrast : 1.5f;
	ContactStrength = Settings ? Settings->ContactStrength : 0.9f;
	bDenoise = (Settings ? Settings->bDenoise : true) && RRFGI::CVarDenoise.GetValueOnGameThread() != 0;
	DenoiseIterations = Settings ? FMath::Clamp(Settings->DenoiseIterations, 1, 6) : 5;
	TemporalAlpha = Settings ? Settings->TemporalAlpha : 0.12f;
	bContactCorrection = Settings ? Settings->bContactCorrection : true;
	bTemporalReconstruction = Settings ? Settings->bTemporalReconstruction : true;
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

	const UWorld* World = InView.Family && InView.Family->Scene ? InView.Family->Scene->GetWorld() : nullptr;
	if (URRFGISubsystem* Subsystem = URRFGISubsystem::Get(World))
	{
		float BestVolume = 0.0f;
		for (const TWeakObjectPtr<ARRFGIVolume>& WeakVolume : Subsystem->GetVolumes())
		{
			ARRFGIVolume* Volume = WeakVolume.Get();
			if (!Volume || !Volume->bEnabled || !Volume->ResponseField || !Volume->ResponseField->HasGpuData())
			{
				continue;
			}

			const float VolumeSize = Volume->GetBounds().GetBox().GetVolume();
			if (VolumeSize >= BestVolume)
			{
				BestVolume = VolumeSize;
				bHasVolume = true;
				VolumeIrradiance = Volume->ResponseField->IrradianceVolumeRHI;
				VolumeVisibility = Volume->ResponseField->VisibilityVolumeRHI;
				const FBox Box = Volume->ResponseField->GetWorldBounds();
				VolumeWorldMin = FVector3f(Box.Min);
				VolumeWorldSize = FVector3f(Box.Max - Box.Min);
				if (DebugMode == 0)
				{
					Intensity *= Volume->IntensityScale;
				}
			}
		}
	}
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
	SceneLightCount = static_cast<uint32>(RRFGIGatherSceneLights(World, Packed, MaxLights, BounceScale));
	for (uint32 i = 0; i < SceneLightCount; ++i)
	{
		LightPosRadius[i] = Packed[i].PosRadius;
		LightColorSpot[i] = Packed[i].ColorSpot;
		LightDirType[i] = Packed[i].DirType;
	}
}

void FRRFGIViewExtension::PrePostProcessPass_RenderThread(
	FRDGBuilder& GraphBuilder,
	const FSceneView& View,
	const FPostProcessingInputs& Inputs)
{
	if (!View.bIsViewInfo || RRFGI::CVarEnable.GetValueOnRenderThread() == 0)
	{
		return;
	}

	if (!Inputs.SceneTextures)
	{
		return;
	}

	const FSceneTextureUniformParameters* SceneTextures = Inputs.SceneTextures->GetContents();
	if (!SceneTextures)
	{
		return;
	}

	FRDGTextureRef SceneColor = SceneTextures->SceneColorTexture;
	FRDGTextureRef SceneDepth = SceneTextures->SceneDepthTexture;
	FRDGTextureRef GBufferA = SceneTextures->GBufferATexture;
	FRDGTextureRef GBufferC = SceneTextures->GBufferCTexture;
	FRDGTextureRef Velocity = SceneTextures->GBufferVelocityTexture;

	if (!SceneColor || !SceneDepth || !GBufferA || !GBufferC)
	{
		return;
	}

	const FIntPoint Extent = SceneColor->Desc.Extent;
	const FIntRect ViewRect = View.UnscaledViewRect;
	const FVector2f InvTextureSize(1.0f / FMath::Max(Extent.X, 1), 1.0f / FMath::Max(Extent.Y, 1));
	const FVector2f ViewRectMin(static_cast<float>(ViewRect.Min.X), static_cast<float>(ViewRect.Min.Y));
	const FVector2f InvViewSize(
		1.0f / static_cast<float>(FMath::Max(ViewRect.Width(), 1)),
		1.0f / static_cast<float>(FMath::Max(ViewRect.Height(), 1)));
	const FMatrix44f ClipToTranslatedWorld(View.ViewMatrices.GetInvTranslatedViewProjectionMatrix());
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
	if (bHasVolume && VolumeIrradiance.IsValid())
	{
		VolumeIrradianceRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(VolumeIrradiance, TEXT("RRFGI.IrradianceVolume")));
		VolumeVisibilityRDG = VolumeVisibility.IsValid()
			? GraphBuilder.RegisterExternalTexture(CreateRenderTarget(VolumeVisibility, TEXT("RRFGI.VisibilityVolume")))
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
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->LinearClampSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->OutIndirect = GraphBuilder.CreateUAV(Indirect);
		for (int32 i = 0; i < 16; ++i)
		{
			Parameters->LightBasis[i] = LightBasis[i];
			Parameters->LightPosRadius[i] = LightPosRadius[i];
			Parameters->LightColorSpot[i] = LightColorSpot[i];
			Parameters->LightDirType[i] = LightDirType[i];
		}
		Parameters->ClipToTranslatedWorld = ClipToTranslatedWorld;
		Parameters->PreViewTranslation = PreViewTranslation;
		Parameters->VolumeWorldMin = VolumeWorldMin;
		Parameters->VolumeWorldSize = FVector3f(
			FMath::Max(VolumeWorldSize.X, 1.0f),
			FMath::Max(VolumeWorldSize.Y, 1.0f),
			FMath::Max(VolumeWorldSize.Z, 1.0f));
		Parameters->InvTextureSize = InvTextureSize;
		Parameters->ViewRectMin = ViewRectMin;
		Parameters->InvViewSize = InvViewSize;
		Parameters->TextureSize = Extent;
		Parameters->bHasVolume = bHasVolume ? 1u : 0u;
		Parameters->LightCount = SceneLightCount;

		TShaderMapRef<FRRFGIEvaluateCS> ComputeShader(GetGlobalShaderMap(View.GetFeatureLevel()));
		FComputeShaderUtils::AddPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.Evaluate"),
			ComputeShader,
			Parameters,
			FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));
	}

	FRDGTextureRef AfterContact = Indirect;
	if (bContactCorrection)
	{
		FRRFGIContactCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIContactCS::FParameters>();
		Parameters->SceneDepthTexture = SceneDepth;
		Parameters->SceneNormalTexture = GBufferA;
		Parameters->IndirectTexture = Indirect;
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->OutIndirect = GraphBuilder.CreateUAV(Contacted);
		Parameters->ClipToTranslatedWorld = ClipToTranslatedWorld;
		Parameters->PreViewTranslation = PreViewTranslation;
		Parameters->InvTextureSize = InvTextureSize;
		Parameters->ViewRectMin = ViewRectMin;
		Parameters->InvViewSize = InvViewSize;
		Parameters->TextureSize = Extent;
		Parameters->ContactRadius = ContactRadius;
		Parameters->AOContrast = AOContrast;

		TShaderMapRef<FRRFGIContactCS> ComputeShader(GetGlobalShaderMap(View.GetFeatureLevel()));
		FComputeShaderUtils::AddPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.Contact"),
			ComputeShader,
			Parameters,
			FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));
		AfterContact = Contacted;
	}

	FRDGTextureRef AfterDenoise = AfterContact;
	if (bDenoise)
	{
		FRDGTextureRef Ping = AfterContact;
		const int32 Iterations = FMath::Clamp(DenoiseIterations, 1, 6);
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
			Parameters->PhiColor = 8.0f;

			TShaderMapRef<FRRFGIDenoiseCS> ComputeShader(GetGlobalShaderMap(View.GetFeatureLevel()));
			FComputeShaderUtils::AddPass(
				GraphBuilder,
				RDG_EVENT_NAME("RRFGI.Denoise %d", 1 << Iteration),
				ComputeShader,
				Parameters,
				FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));
			Ping = Pong;
		}
		AfterDenoise = Ping;
	}

	FRDGTextureRef FinalIndirect = AfterDenoise;
	if (bTemporalReconstruction)
	{
		FRDGTextureRef HistoryIndirectRDG = AfterDenoise;
		uint32 bValidHistory = 0;

		if (HistoryIndirect.IsValid() && HistoryExtent == Extent)
		{
			HistoryIndirectRDG = GraphBuilder.RegisterExternalTexture(HistoryIndirect);
			bValidHistory = 1;
		}

		FRRFGITemporalCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGITemporalCS::FParameters>();
		Parameters->CurrentIndirect = AfterDenoise;
		Parameters->HistoryIndirect = HistoryIndirectRDG;
		Parameters->VelocityTexture = Velocity ? Velocity : AfterContact;
		Parameters->LinearClampSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->OutIndirect = GraphBuilder.CreateUAV(TemporallyFiltered);
		Parameters->InvTextureSize = InvTextureSize;
		Parameters->TextureSize = Extent;
		Parameters->TemporalAlpha = TemporalAlpha;
		Parameters->bValidHistory = bValidHistory;

		TShaderMapRef<FRRFGITemporalCS> ComputeShader(GetGlobalShaderMap(View.GetFeatureLevel()));
		FComputeShaderUtils::AddPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.Temporal"),
			ComputeShader,
			Parameters,
			FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));

		FinalIndirect = TemporallyFiltered;
		GraphBuilder.QueueTextureExtraction(TemporallyFiltered, &HistoryIndirect);
		HistoryExtent = Extent;
	}

	{
		FRDGTextureRef SceneColorCopy = GraphBuilder.CreateTexture(SceneColor->Desc, TEXT("RRFGI.SceneColorCopy"));
		AddCopyTexturePass(GraphBuilder, SceneColor, SceneColorCopy);

		FRRFGICompositePS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGICompositePS::FParameters>();
		Parameters->SceneColorTexture = SceneColorCopy;
		Parameters->SceneBaseColorTexture = GBufferC;
		Parameters->IndirectTexture = FinalIndirect;
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->Intensity = DebugMode != 0 ? 1.0f : Intensity;
		Parameters->ContactStrength = ContactStrength;
		Parameters->DebugMode = static_cast<uint32>(FMath::Clamp(DebugMode, 0, 5));
		Parameters->bHasVolume = bHasVolume ? 1u : 0u;
		Parameters->RenderTargets[0] = FRenderTargetBinding(SceneColor, ERenderTargetLoadAction::ENoAction);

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

