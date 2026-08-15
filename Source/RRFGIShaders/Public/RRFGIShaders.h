#pragma once

#include "CoreMinimal.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"
#include "RenderGraphUtils.h"

class FRRFGIEvaluateCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIEvaluateCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIEvaluateCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneDepthTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneNormalTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneBaseColorTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, IrradianceVolume)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, VisibilityVolume)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutIndirect)
		SHADER_PARAMETER_ARRAY(FVector4f, LightBasis, [16])
		SHADER_PARAMETER_ARRAY(FVector4f, LightPosRadius, [16])
		SHADER_PARAMETER_ARRAY(FVector4f, LightColorSpot, [16])
		SHADER_PARAMETER_ARRAY(FVector4f, LightDirType, [16])
		SHADER_PARAMETER(FMatrix44f, ClipToTranslatedWorld)
		SHADER_PARAMETER(FVector3f, PreViewTranslation)
		SHADER_PARAMETER(FVector3f, VolumeWorldMin)
		SHADER_PARAMETER(FVector3f, VolumeWorldSize)
		SHADER_PARAMETER(FVector2f, InvTextureSize)
		SHADER_PARAMETER(FVector2f, ViewRectMin)
		SHADER_PARAMETER(FVector2f, InvViewSize)
		SHADER_PARAMETER(FIntPoint, TextureSize)
		SHADER_PARAMETER(uint32, bHasVolume)
		SHADER_PARAMETER(uint32, LightCount)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIContactCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIContactCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIContactCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneDepthTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneNormalTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, IndirectTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutIndirect)
		SHADER_PARAMETER(FMatrix44f, ClipToTranslatedWorld)
		SHADER_PARAMETER(FVector3f, PreViewTranslation)
		SHADER_PARAMETER(FVector2f, InvTextureSize)
		SHADER_PARAMETER(FVector2f, ViewRectMin)
		SHADER_PARAMETER(FVector2f, InvViewSize)
		SHADER_PARAMETER(FIntPoint, TextureSize)
		SHADER_PARAMETER(float, ContactRadius)
		SHADER_PARAMETER(float, AOContrast)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIDenoiseCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIDenoiseCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIDenoiseCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneDepthTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneNormalTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, IndirectTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutIndirect)
		SHADER_PARAMETER(FMatrix44f, ClipToTranslatedWorld)
		SHADER_PARAMETER(FVector3f, PreViewTranslation)
		SHADER_PARAMETER(FVector2f, InvTextureSize)
		SHADER_PARAMETER(FVector2f, ViewRectMin)
		SHADER_PARAMETER(FVector2f, InvViewSize)
		SHADER_PARAMETER(FIntPoint, TextureSize)
		SHADER_PARAMETER(int32, Step)
		SHADER_PARAMETER(float, PhiNormal)
		SHADER_PARAMETER(float, PhiDepth)
		SHADER_PARAMETER(float, PhiColor)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGITemporalCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGITemporalCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGITemporalCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, CurrentIndirect)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, HistoryIndirect)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, VelocityTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutIndirect)
		SHADER_PARAMETER(FVector2f, InvTextureSize)
		SHADER_PARAMETER(FIntPoint, TextureSize)
		SHADER_PARAMETER(float, TemporalAlpha)
		SHADER_PARAMETER(uint32, bValidHistory)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGICompositePS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGICompositePS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGICompositePS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneColorTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneBaseColorTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, IndirectTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER(float, Intensity)
		SHADER_PARAMETER(float, ContactStrength)
		SHADER_PARAMETER(uint32, DebugMode)
		SHADER_PARAMETER(uint32, bHasVolume)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
