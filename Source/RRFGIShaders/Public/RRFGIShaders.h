// Copyright 2026 3DAW. All Rights Reserved.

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
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailIrradiance0)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailVisibility0)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailIrradiance1)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailVisibility1)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailIrradiance2)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailVisibility2)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailIrradiance3)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailVisibility3)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailIrradiance4)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailVisibility4)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailIrradiance5)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailVisibility5)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailIrradiance6)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailVisibility6)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailIrradiance7)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DetailVisibility7)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutIndirect)
		SHADER_PARAMETER_ARRAY(FVector4f, LightBasis, [16])
		SHADER_PARAMETER_ARRAY(FVector4f, LightPosRadius, [16])
		SHADER_PARAMETER_ARRAY(FVector4f, LightColorSpot, [16])
		SHADER_PARAMETER_ARRAY(FVector4f, LightDirType, [16])
		SHADER_PARAMETER(FMatrix44f, ClipToTranslatedWorld)
		SHADER_PARAMETER(FVector3f, PreViewTranslation)
		SHADER_PARAMETER(FVector3f, CameraWorldPos)
		SHADER_PARAMETER(FVector3f, VolumeWorldMin)
		SHADER_PARAMETER(FVector3f, VolumeWorldSize)
		SHADER_PARAMETER(FVector3f, VolumeDimensions)
		SHADER_PARAMETER(FVector2f, InvTextureSize)
		SHADER_PARAMETER(FVector2f, ViewRectMin)
		SHADER_PARAMETER(FVector2f, InvViewSize)
		SHADER_PARAMETER(FIntPoint, TextureSize)
		SHADER_PARAMETER(uint32, bHasVolume)
		SHADER_PARAMETER(uint32, LightCount)
		SHADER_PARAMETER(uint32, bRealtimeLightsEnabled)
		SHADER_PARAMETER(float, RealtimeLightSoftness)
		SHADER_PARAMETER(float, FilterStrength)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, AmbientHDRI)
		SHADER_PARAMETER_SAMPLER(SamplerState, AmbientSampler)
		SHADER_PARAMETER(uint32, bHasAmbientHDRI)
		SHADER_PARAMETER(uint32, bAmbientEnable)
		SHADER_PARAMETER(FVector3f, AmbientColor)
		SHADER_PARAMETER(float, AmbientIntensity)
		SHADER_PARAMETER(float, AmbientExposure)
		SHADER_PARAMETER(float, AmbientContrast)
		SHADER_PARAMETER(float, AmbientSaturation)
		SHADER_PARAMETER(float, AmbientRotation)
		SHADER_PARAMETER(float, AmbientShadowFill)
		SHADER_PARAMETER_ARRAY(FVector4f, DetailWorldMin, [8])
		SHADER_PARAMETER_ARRAY(FVector4f, DetailWorldSize, [8])
		SHADER_PARAMETER_ARRAY(FVector4f, DetailDimensions, [8])
		SHADER_PARAMETER(uint32, DetailCount)
		SHADER_PARAMETER_ARRAY(FVector4f, BlockMin, [8])
		SHADER_PARAMETER_ARRAY(FVector4f, BlockMax, [8])
		SHADER_PARAMETER(uint32, BlockCount)
		SHADER_PARAMETER(float, RegionFadeCm)
		SHADER_PARAMETER(float, VolumeIntensity)
		SHADER_PARAMETER(uint32, bLumenSnapshot)
		SHADER_PARAMETER(uint32, VolumeMixMode)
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
		SHADER_PARAMETER(FVector3f, CameraWorldPos)
		SHADER_PARAMETER(FVector2f, InvTextureSize)
		SHADER_PARAMETER(FVector2f, ViewRectMin)
		SHADER_PARAMETER(FVector2f, InvViewSize)
		SHADER_PARAMETER(FIntPoint, TextureSize)
		SHADER_PARAMETER(float, ContactRadius)
		SHADER_PARAMETER(float, ContactFalloff)
		SHADER_PARAMETER(float, AOContrast)
		SHADER_PARAMETER(float, ContactSoftness)
		SHADER_PARAMETER(uint32, bLumenSnapshot)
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
		SHADER_PARAMETER(FVector3f, CameraWorldPos)
		SHADER_PARAMETER(uint32, DenoiseMethod)
		SHADER_PARAMETER(float, SigmaSpatial)
		SHADER_PARAMETER(float, SigmaRange)
		SHADER_PARAMETER(int32, SearchRadius)
		SHADER_PARAMETER(int32, PatchRadius)
		SHADER_PARAMETER(float, WaveletThreshold)
		SHADER_PARAMETER(float, Strength)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGICleanupCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGICleanupCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGICleanupCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneDepthTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneNormalTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, IndirectTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutIndirect)
		SHADER_PARAMETER(FMatrix44f, ClipToTranslatedWorld)
		SHADER_PARAMETER(FVector3f, PreViewTranslation)
		SHADER_PARAMETER(FVector3f, CameraWorldPos)
		SHADER_PARAMETER(FVector2f, InvTextureSize)
		SHADER_PARAMETER(FVector2f, ViewRectMin)
		SHADER_PARAMETER(FVector2f, InvViewSize)
		SHADER_PARAMETER(FIntPoint, TextureSize)
		SHADER_PARAMETER(float, VoxelCm)
		SHADER_PARAMETER(float, FilterStrength)
		SHADER_PARAMETER(uint32, bLumenSnapshot)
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
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneDepthTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutIndirect)
		SHADER_PARAMETER(FMatrix44f, ClipToTranslatedWorld)
		SHADER_PARAMETER(FMatrix44f, PrevTranslatedWorldToClip)
		SHADER_PARAMETER(FVector3f, PreViewTranslation)
		SHADER_PARAMETER(FVector3f, PrevPreViewTranslation)
		SHADER_PARAMETER(FVector2f, InvTextureSize)
		SHADER_PARAMETER(FVector2f, ViewRectMin)
		SHADER_PARAMETER(FVector2f, InvViewSize)
		SHADER_PARAMETER(FVector2f, ViewSize)
		SHADER_PARAMETER(FIntPoint, TextureSize)
		SHADER_PARAMETER(float, TemporalAlpha)
		SHADER_PARAMETER(uint32, bValidHistory)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIScreenGICS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIScreenGICS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIScreenGICS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneDepthTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneNormalTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneColorTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, IndirectTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutIndirect)
		SHADER_PARAMETER(FMatrix44f, ClipToTranslatedWorld)
		SHADER_PARAMETER(FMatrix44f, TranslatedWorldToClip)
		SHADER_PARAMETER(FVector3f, PreViewTranslation)
		SHADER_PARAMETER(FVector3f, CameraWorldPos)
		SHADER_PARAMETER(FVector2f, InvTextureSize)
		SHADER_PARAMETER(FVector2f, ViewRectMin)
		SHADER_PARAMETER(FVector2f, InvViewSize)
		SHADER_PARAMETER(FVector2f, ViewSize)
		SHADER_PARAMETER(FIntPoint, TextureSize)
		SHADER_PARAMETER(float, Strength)
		SHADER_PARAMETER(float, MaxDistance)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIScreenShadowCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIScreenShadowCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIScreenShadowCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneDepthTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneNormalTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>, OutShadow)
		SHADER_PARAMETER_ARRAY(FVector4f, LightPosRadius, [16])
		SHADER_PARAMETER_ARRAY(FVector4f, LightColorSpot, [16])
		SHADER_PARAMETER_ARRAY(FVector4f, LightDirType, [16])
		SHADER_PARAMETER(FMatrix44f, ClipToTranslatedWorld)
		SHADER_PARAMETER(FMatrix44f, TranslatedWorldToClip)
		SHADER_PARAMETER(FVector3f, PreViewTranslation)
		SHADER_PARAMETER(FVector3f, CameraWorldPos)
		SHADER_PARAMETER(FVector2f, InvTextureSize)
		SHADER_PARAMETER(FVector2f, ViewRectMin)
		SHADER_PARAMETER(FVector2f, InvViewSize)
		SHADER_PARAMETER(FVector2f, ViewSize)
		SHADER_PARAMETER(FIntPoint, TextureSize)
		SHADER_PARAMETER(uint32, LightCount)
		SHADER_PARAMETER(float, MaxDistance)
		SHADER_PARAMETER(float, Thickness)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, HistoryShadow)
		SHADER_PARAMETER_SAMPLER(SamplerState, LinearClampSampler)
		SHADER_PARAMETER(FMatrix44f, PrevTranslatedWorldToClip)
		SHADER_PARAMETER(FVector3f, PrevPreViewTranslation)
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
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneDepthTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, IndirectTexture)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER(float, Intensity)
		SHADER_PARAMETER(float, ContactStrength)
		SHADER_PARAMETER(float, Bounce1)
		SHADER_PARAMETER(float, Bounce2)
		SHADER_PARAMETER(float, Bounce3)
		SHADER_PARAMETER(float, PreserveDirect)
		SHADER_PARAMETER(float, ShadowSoftness)
		SHADER_PARAMETER(float, BakedShadowStrength)
		SHADER_PARAMETER(float, BakedShadowBlur)
		SHADER_PARAMETER(FVector2f, InvTextureSize)
		SHADER_PARAMETER(uint32, CompositeMode)
		SHADER_PARAMETER(uint32, DebugMode)
		SHADER_PARAMETER(uint32, bHasVolume)
		SHADER_PARAMETER(uint32, bApplyBakedShadows)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, OccupancyTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ScreenShadowTexture)
		SHADER_PARAMETER(float, ScreenShadowStrength)
		SHADER_PARAMETER(uint32, bApplyScreenShadows)
		SHADER_PARAMETER(uint32, bLumenSnapshot)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIVoxelizeCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIVoxelizeCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIVoxelizeCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, Triangles)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, Occupancy)
		SHADER_PARAMETER(FVector3f, VolumeWorldMin)
		SHADER_PARAMETER(FVector3f, VolumeWorldSize)
		SHADER_PARAMETER(FIntVector, OccupancyDim)
		SHADER_PARAMETER(uint32, TriangleCount)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIOccupancyMaskCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIOccupancyMaskCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIOccupancyMaskCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, Occupancy)
		SHADER_PARAMETER(FVector3f, VolumeWorldMin)
		SHADER_PARAMETER(FVector3f, VolumeWorldSize)
		SHADER_PARAMETER(FIntVector, OccupancyDim)
		SHADER_PARAMETER_ARRAY(FVector4f, BlockMin, [8])
		SHADER_PARAMETER_ARRAY(FVector4f, BlockMax, [8])
		SHADER_PARAMETER(uint32, BlockCount)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIGpuBakeCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIGpuBakeCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIGpuBakeCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, Occupancy)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<float4>, OutIrradiance)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<float4>, OutVisibility)
		SHADER_PARAMETER_ARRAY(FVector4f, LightPosRadius, [16])
		SHADER_PARAMETER_ARRAY(FVector4f, LightColorSpot, [16])
		SHADER_PARAMETER_ARRAY(FVector4f, LightDirType, [16])
		SHADER_PARAMETER(FVector3f, VolumeWorldMin)
		SHADER_PARAMETER(FVector3f, VolumeWorldSize)
		SHADER_PARAMETER(FVector3f, SkyColor)
		SHADER_PARAMETER(FIntVector, VolumeDim)
		SHADER_PARAMETER(FIntVector, OccupancyDim)
		SHADER_PARAMETER(uint32, LightCount)
		SHADER_PARAMETER(uint32, SampleCount)
		SHADER_PARAMETER(uint32, bSurfaceOnly)
		SHADER_PARAMETER(uint32, bIncludeSky)
		SHADER_PARAMETER(uint32, bSoftShadows)
		SHADER_PARAMETER(uint32, bBakeLightShadows)
		SHADER_PARAMETER(float, RayLength)
		SHADER_PARAMETER(float, ShellCm)
		SHADER_PARAMETER(float, AOContrast)
		SHADER_PARAMETER(float, AOFalloff)
		SHADER_PARAMETER(float, ShadowSoftnessCm)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIGpuPreviewCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIGpuPreviewCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIGpuPreviewCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, IrradianceVolume)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, VisibilityVolume)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float4>, OutPreviewIrradiance)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float4>, OutPreviewVisibility)
		SHADER_PARAMETER(FIntVector, VolumeDim)
		SHADER_PARAMETER(int32, PreviewDim)
		SHADER_PARAMETER(int32, PreviewStride)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIGpuDumpCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIGpuDumpCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIGpuDumpCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, IrradianceVolume)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, VisibilityVolume)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint2>, OutPacked)
		SHADER_PARAMETER(FIntVector, VolumeDim)
		SHADER_PARAMETER(uint32, VoxelCount)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIGpuPackCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIGpuPackCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIGpuPackCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, IrradianceVolume)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, VisibilityVolume)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, OutCount)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint4>, OutVoxels)
		SHADER_PARAMETER(FIntVector, VolumeDim)
		SHADER_PARAMETER(uint32, MaxVoxels)
		SHADER_PARAMETER(uint32, PackStride)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIGpuScatterCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIGpuScatterCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIGpuScatterCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint4>, Voxels)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<float4>, OutIrradiance)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<float4>, OutVisibility)
		SHADER_PARAMETER(FIntVector, VolumeDim)
		SHADER_PARAMETER(uint32, VoxelCount)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIGpuBounceCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIGpuBounceCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIGpuBounceCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, Occupancy)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, DirectIrradiance)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, AccIrradiance)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<float4>, OutIrradiance)
		SHADER_PARAMETER(FVector3f, VolumeWorldMin)
		SHADER_PARAMETER(FVector3f, VolumeWorldSize)
		SHADER_PARAMETER(FVector3f, SkyColor)
		SHADER_PARAMETER(FVector3f, BounceAlbedo)
		SHADER_PARAMETER(FIntVector, VolumeDim)
		SHADER_PARAMETER(FIntVector, OccupancyDim)
		SHADER_PARAMETER(uint32, SampleCount)
		SHADER_PARAMETER(float, BounceRayLength)
		SHADER_PARAMETER(float, ShellCm)
		SHADER_PARAMETER(float, BounceScale)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIGpuPropagateCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIGpuPropagateCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIGpuPropagateCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<uint>, Occupancy)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, InIrradiance)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<float4>, OutIrradiance)
		SHADER_PARAMETER(FIntVector, VolumeDim)
		SHADER_PARAMETER(FIntVector, OccupancyDim)
		SHADER_PARAMETER(float, Bleed)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FRRFGIGpuBlurCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FRRFGIGpuBlurCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FRRFGIGpuBlurCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, InIrradiance)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, InVisibility)
		SHADER_PARAMETER_SAMPLER(SamplerState, PointClampSampler)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<float4>, OutIrradiance)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<float4>, OutVisibility)
		SHADER_PARAMETER(FIntVector, VolumeDim)
		SHADER_PARAMETER(uint32, bFillEmpty)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FSRRBResidualCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FSRRBResidualCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FSRRBResidualCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<float4>, ResidualTexture)
		SHADER_PARAMETER(uint32, GridDim)
		SHADER_PARAMETER(float, SyntheticPhase)
		SHADER_PARAMETER(float, MaxResidual)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FSRRBClassifyCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FSRRBClassifyCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FSRRBClassifyCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, ResidualTexture)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<float>, KeepMask)
		SHADER_PARAMETER(uint32, GridDim)
		SHADER_PARAMETER(float, ErrorThreshold)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FSRRBValidateCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FSRRBValidateCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FSRRBValidateCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, ResidualTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D, KeepMask)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, StatsBuffer)
		SHADER_PARAMETER(uint32, GridDim)
		SHADER_PARAMETER(uint32, MaxBricks)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FSRRBApplyCS : public FGlobalShader
{
	DECLARE_EXPORTED_GLOBAL_SHADER(FSRRBApplyCS, RRFGISHADERS_API);
	SHADER_USE_PARAMETER_STRUCT(FSRRBApplyCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D, IndirectTexture)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutIndirect)
		SHADER_PARAMETER(float, SRRBBlend)
		SHADER_PARAMETER(uint32, bSRRBEnabled)
		SHADER_PARAMETER(FVector2f, InvTextureSize)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
