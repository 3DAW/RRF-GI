#include "RRFGIViewExtension.h"
#include "RRFGIShaders.h"
#include "RRFGISettings.h"
#include "RRFGISubsystem.h"
#include "RRFGIVolume.h"
#include "RRFGIVolumeComponent.h"

#include "SceneView.h"
#include "PostProcess/PostProcessMaterialInputs.h"
#include "PostProcess/PostProcessing.h"
#include "SceneTextureParameters.h"
#include "ScreenPass.h"
#include "RenderTargetPool.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "UObject/UObjectIterator.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/LocalLightComponent.h"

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
	}
}

bool FRRFGIViewExtension::IsActiveThisFrame_Internal(const FSceneViewExtensionContext& Context) const
{
	return RRFGI::CVarEnable.GetValueOnAnyThread() != 0;
}

void FRRFGIViewExtension::SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView)
{
	GatherLightBasis(InView);

	const URRFGISettings* Settings = GetDefault<URRFGISettings>();
	Intensity = Settings ? Settings->Intensity * RRFGI::CVarIntensity.GetValueOnGameThread() : 1.0f;
	ContactRadius = Settings ? Settings->ContactRadius : 1.5f;
	TemporalAlpha = Settings ? Settings->TemporalAlpha : 0.12f;
	bContactCorrection = Settings ? Settings->bContactCorrection : true;
	bTemporalReconstruction = Settings ? Settings->bTemporalReconstruction : true;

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
				Intensity *= Volume->IntensityScale;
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
	const int32 MaxLights = Settings ? Settings->MaxDynamicLights : 8;
	int32 LightCount = 0;

	auto Accumulate = [this](const FVector3f& Direction, const FLinearColor& Color, float Weight)
	{
		const FVector3f Dir = Direction.GetSafeNormal();
		for (int32 k = 0; k < 16; ++k)
		{
			const FVector3f Axis = RRFGI::BasisDirection(k, 16);
			const float Response = FMath::Max(0.0f, FVector3f::DotProduct(Dir, Axis));
			const FLinearColor Contribution = Color * (Response * Weight);
			LightBasis[k] += FVector4f(Contribution.R, Contribution.G, Contribution.B, Response * Weight);
		}
	};

	for (TObjectIterator<UDirectionalLightComponent> It; It && LightCount < MaxLights; ++It)
	{
		UDirectionalLightComponent* Light = *It;
		if (!Light || !Light->IsRegistered() || Light->GetWorld() != World || !Light->IsVisible())
		{
			continue;
		}

		const FVector3f Dir = -FVector3f(Light->GetDirection());
		Accumulate(Dir, Light->GetColoredLightBrightness(), 1.0f);
		++LightCount;
	}

	if (!Settings || Settings->bUseSkyLight)
	{
		for (TObjectIterator<USkyLightComponent> It; It; ++It)
		{
			USkyLightComponent* Sky = *It;
			if (!Sky || !Sky->IsRegistered() || Sky->GetWorld() != World || !Sky->IsVisible())
			{
				continue;
			}

			const FLinearColor SkyColor = Sky->GetLightColor() * Sky->Intensity * 0.08f;
			Accumulate(FVector3f::UpVector, SkyColor, 1.0f);
			break;
		}
	}

	for (TObjectIterator<ULocalLightComponent> It; It && LightCount < MaxLights; ++It)
	{
		ULocalLightComponent* Light = *It;
		if (!Light || !Light->IsRegistered() || Light->GetWorld() != World || !Light->IsVisible())
		{
			continue;
		}

		const FVector3f Dir = FVector3f::UpVector;
		Accumulate(Dir, Light->GetColoredLightBrightness() * 0.15f, 0.35f);
		++LightCount;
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

	Inputs.Validate();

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
	const FRDGTextureDesc IndirectDesc = FRDGTextureDesc::Create2D(
		Extent,
		PF_FloatRGBA,
		FClearValueBinding::Black,
		TexCreate_ShaderResource | TexCreate_UAV);

	FRDGTextureRef Indirect = GraphBuilder.CreateTexture(IndirectDesc, TEXT("RRFGI.Indirect"));
	FRDGTextureRef Contacted = GraphBuilder.CreateTexture(IndirectDesc, TEXT("RRFGI.Contact"));
	FRDGTextureRef TemporallyFiltered = GraphBuilder.CreateTexture(IndirectDesc, TEXT("RRFGI.Temporal"));

	FRDGTextureDesc DummyDesc = FRDGTextureDesc::Create3D(
		FIntVector(1, 1, 1),
		PF_FloatRGBA,
		FClearValueBinding::Black,
		TexCreate_ShaderResource | TexCreate_UAV);
	FRDGTextureRef VolumeIrradianceRDG = GraphBuilder.CreateTexture(DummyDesc, TEXT("RRFGI.DummyVolume"));
	FRDGTextureRef VolumeVisibilityRDG = VolumeIrradianceRDG;

	if (bHasVolume && VolumeIrradiance.IsValid())
	{
		VolumeIrradianceRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(VolumeIrradiance, TEXT("RRFGI.IrradianceVolume")));
		if (VolumeVisibility.IsValid())
		{
			VolumeVisibilityRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(VolumeVisibility, TEXT("RRFGI.VisibilityVolume")));
		}
	}

	{
		FRRFGIEvaluateCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIEvaluateCS::FParameters>();
		Parameters->View = View.ViewUniformBuffer;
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
		}
		Parameters->VolumeWorldMin = VolumeWorldMin;
		Parameters->VolumeWorldSize = FVector3f(
			FMath::Max(VolumeWorldSize.X, 1.0f),
			FMath::Max(VolumeWorldSize.Y, 1.0f),
			FMath::Max(VolumeWorldSize.Z, 1.0f));
		Parameters->TextureSize = Extent;
		Parameters->Intensity = Intensity;
		Parameters->bHasVolume = bHasVolume ? 1u : 0u;

		TShaderMapRef<FRRFGIEvaluateCS> ComputeShader(View.ShaderMap);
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
		Parameters->View = View.ViewUniformBuffer;
		Parameters->SceneDepthTexture = SceneDepth;
		Parameters->SceneNormalTexture = GBufferA;
		Parameters->IndirectTexture = Indirect;
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->OutIndirect = GraphBuilder.CreateUAV(Contacted);
		Parameters->TextureSize = Extent;
		Parameters->ContactRadius = ContactRadius;

		TShaderMapRef<FRRFGIContactCS> ComputeShader(View.ShaderMap);
		FComputeShaderUtils::AddPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.Contact"),
			ComputeShader,
			Parameters,
			FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));
		AfterContact = Contacted;
	}

	FRDGTextureRef FinalIndirect = AfterContact;
	if (bTemporalReconstruction)
	{
		FRDGTextureRef HistoryIndirectRDG = AfterContact;
		FRDGTextureRef HistoryDepthRDG = SceneDepth;
		uint32 bValidHistory = 0;

		if (HistoryIndirect.IsValid() && HistoryDepth.IsValid() && HistoryExtent == Extent)
		{
			HistoryIndirectRDG = GraphBuilder.RegisterExternalTexture(HistoryIndirect);
			HistoryDepthRDG = GraphBuilder.RegisterExternalTexture(HistoryDepth);
			bValidHistory = 1;
		}

		FRRFGITemporalCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGITemporalCS::FParameters>();
		Parameters->View = View.ViewUniformBuffer;
		Parameters->SceneDepthTexture = SceneDepth;
		Parameters->SceneNormalTexture = GBufferA;
		Parameters->VelocityTexture = Velocity ? Velocity : SceneDepth;
		Parameters->CurrentIndirect = AfterContact;
		Parameters->HistoryIndirect = HistoryIndirectRDG;
		Parameters->HistoryDepth = HistoryDepthRDG;
		Parameters->LinearClampSampler = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->OutIndirect = GraphBuilder.CreateUAV(TemporallyFiltered);
		Parameters->TextureSize = Extent;
		Parameters->TemporalAlpha = TemporalAlpha;
		Parameters->bValidHistory = bValidHistory;

		TShaderMapRef<FRRFGITemporalCS> ComputeShader(View.ShaderMap);
		FComputeShaderUtils::AddPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.Temporal"),
			ComputeShader,
			Parameters,
			FComputeShaderUtils::GetGroupCount(Extent, FIntPoint(8, 8)));

		FinalIndirect = TemporallyFiltered;
		GraphBuilder.QueueTextureExtraction(TemporallyFiltered, &HistoryIndirect);
		GraphBuilder.QueueTextureExtraction(SceneDepth, &HistoryDepth);
		HistoryExtent = Extent;
	}

	{
		FRRFGICompositePS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGICompositePS::FParameters>();
		Parameters->View = View.ViewUniformBuffer;
		Parameters->SceneColorTexture = SceneColor;
		Parameters->SceneBaseColorTexture = GBufferC;
		Parameters->IndirectTexture = FinalIndirect;
		Parameters->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
		Parameters->Intensity = Intensity;
		Parameters->RenderTargets[0] = FRenderTargetBinding(SceneColor, ERenderTargetLoadAction::ELoad);

		TShaderMapRef<FScreenPassVS> VertexShader(View.ShaderMap);
		TShaderMapRef<FRRFGICompositePS> PixelShader(View.ShaderMap);
		const FScreenPassTextureViewport Viewport(SceneColor);

		AddDrawScreenPass(
			GraphBuilder,
			RDG_EVENT_NAME("RRFGI.Composite"),
			View,
			Viewport,
			Viewport,
			VertexShader,
			PixelShader,
			Parameters);
	}
}
