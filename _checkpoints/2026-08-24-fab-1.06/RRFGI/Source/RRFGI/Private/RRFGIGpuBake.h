// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "RRFGITypes.h"
#include "RRFGISceneLights.h"
#include "RHIGPUReadback.h"
#include "Math/Float16Color.h"

class UWorld;
class AActor;

inline constexpr uint32 RRFGIBakeMagicV1 = 0x31464752u;
inline constexpr uint32 RRFGIBakeMagicV2 = 0x32464752u;
inline constexpr uint32 RRFGIBakeMagicV3 = 0x33464752u;
inline constexpr uint32 RRFGIBakeMagicV4 = 0x34464752u;
inline constexpr int32 RRFGIBakeVoxelBytes = 20;
inline constexpr int32 RRFGIBakeHeaderV1Bytes = 12;
inline constexpr int32 RRFGIBakeHeaderV2Bytes = 36;
inline constexpr int32 RRFGIBakeStateFloats = 40;
inline constexpr int32 RRFGIBakeStateBytes = RRFGIBakeStateFloats * 4;
inline constexpr int32 RRFGIBakePathBytes = 256;
inline constexpr int32 RRFGIBakeHeaderV3Bytes = RRFGIBakeHeaderV2Bytes + RRFGIBakeStateBytes + RRFGIBakePathBytes;
inline constexpr int32 RRFGIBakeDenseHeaderBytes = RRFGIBakeHeaderV3Bytes + 8;

inline constexpr int32 RRFGIMaxStoreBytes = 280 * 1024 * 1024;

/** Dense store copies two float16 volumes. 256^3 is ~268 MB. */
inline bool RRFGIDenseStoreFits(int32 Dim)
{
	if (Dim < 8 || Dim > RRFGI_MAX_SNAPSHOT_DIM)
	{
		return false;
	}
	const int64 VoxelCount = static_cast<int64>(Dim) * Dim * Dim;
	const int64 Bytes = VoxelCount * 2 * static_cast<int64>(sizeof(FFloat16Color));
	return Bytes > 0 && Bytes <= RRFGIMaxStoreBytes;
}

inline void RRFGIPackStoredState(float Out[RRFGIBakeStateFloats], const FRRFGIStoredVolumeState& S)
{
	FMemory::Memzero(Out, RRFGIBakeStateBytes);
	Out[0] = static_cast<float>(S.Bake.Resolution);
	Out[1] = static_cast<float>(static_cast<uint8>(S.Bake.Quality));
	Out[2] = S.Bake.BakeSource == ERRFGIBakeSource::LumenSnapshot ? 2.0f : 1.0f;
	Out[3] = static_cast<float>(S.Bake.MonteCarloSamples);
	Out[4] = S.Bake.OcclusionRayLength;
	Out[5] = S.Bake.AOContrast;
	Out[6] = S.Bake.bMonteCarlo ? 1.0f : 0.0f;
	Out[7] = S.Bake.bSoftAreaShadows ? 1.0f : 0.0f;
	Out[8] = S.Bake.bBakeLightShadows ? 1.0f : 0.0f;
	Out[9] = S.Bake.bSurfaceVoxelsOnly ? 1.0f : 0.0f;
	Out[10] = S.Bake.SurfaceShellCm;
	Out[11] = S.Bake.AOFalloff;
	Out[12] = S.Bake.bIncludeSky ? 1.0f : 0.0f;
	Out[13] = S.Bake.bIncludeEmissive ? 1.0f : 0.0f;
	Out[14] = S.IntensityScale;
	Out[15] = S.FilterStrength;
	Out[16] = S.Contact.bEnable ? 1.0f : 0.0f;
	Out[17] = S.Contact.Strength;
	Out[18] = S.Contact.RadiusCm;
	Out[19] = S.Contact.Falloff;
	Out[20] = S.Contact.Contrast;
	Out[21] = S.Ambient.bEnable ? 1.0f : 0.0f;
	Out[22] = S.Ambient.Intensity;
	Out[23] = S.Ambient.Color.R;
	Out[24] = S.Ambient.Color.G;
	Out[25] = S.Ambient.Color.B;
	Out[26] = S.Ambient.Exposure;
	Out[27] = S.Ambient.Contrast;
	Out[28] = S.Ambient.Saturation;
	Out[29] = S.Ambient.Rotation;
	Out[30] = S.Ambient.ShadowFill;
	Out[31] = S.bEnabled ? 1.0f : 0.0f;
	Out[32] = S.PreviewPointSize;
	Out[33] = S.Preview.WallDensity;
	Out[34] = S.Preview.EdgeDensity;
	Out[35] = S.Preview.CornerDensity;
	Out[36] = static_cast<float>(S.Preview.MaxPoints);
	Out[37] = static_cast<float>(static_cast<uint8>(S.PreviewMode));
	Out[38] = S.bShowBakePreview ? 1.0f : 0.0f;
	Out[39] = S.Preview.EmptyDensity;
}

inline void RRFGIUnpackStoredState(const float In[RRFGIBakeStateFloats], FRRFGIStoredVolumeState& S)
{
	S.Bake.Resolution = FMath::Clamp(FMath::RoundToInt(In[0]), 8, RRFGI_MAX_SNAPSHOT_DIM);
	S.Bake.Quality = static_cast<ERRFGIBakeQuality>(FMath::Clamp(FMath::RoundToInt(In[1]), 0, 3));
	S.Bake.BakeDevice = ERRFGIBakeDevice::GPU;
	S.Bake.BakeSource = FMath::RoundToInt(In[2]) >= 2 ? ERRFGIBakeSource::LumenSnapshot : ERRFGIBakeSource::GPU;
	S.Bake.MonteCarloSamples = FMath::Clamp(FMath::RoundToInt(In[3]), 0, 64);
	S.Bake.OcclusionRayLength = In[4];
	S.Bake.AOContrast = In[5];
	S.Bake.bMonteCarlo = In[6] >= 0.5f;
	S.Bake.bSoftAreaShadows = In[7] >= 0.5f;
	S.Bake.bBakeLightShadows = In[8] >= 0.5f;
	S.Bake.bSurfaceVoxelsOnly = In[9] >= 0.5f;
	S.Bake.SurfaceShellCm = In[10];
	S.Bake.AOFalloff = In[11];
	S.Bake.bIncludeSky = In[12] >= 0.5f;
	S.Bake.bIncludeEmissive = In[13] >= 0.5f;
	S.IntensityScale = In[14];
	S.FilterStrength = In[15];
	S.Contact.bEnable = In[16] >= 0.5f;
	S.Contact.Strength = In[17];
	S.Contact.RadiusCm = In[18];
	S.Contact.Falloff = In[19];
	S.Contact.Contrast = In[20];
	S.Ambient.bEnable = In[21] >= 0.5f;
	S.Ambient.Intensity = In[22];
	S.Ambient.Color = FLinearColor(In[23], In[24], In[25], 1.0f);
	S.Ambient.Exposure = In[26];
	S.Ambient.Contrast = In[27];
	S.Ambient.Saturation = In[28];
	S.Ambient.Rotation = In[29];
	S.Ambient.ShadowFill = In[30];
	S.bEnabled = In[31] >= 0.5f;
	S.PreviewPointSize = In[32];
	S.Preview.WallDensity = In[33];
	S.Preview.EdgeDensity = In[34];
	S.Preview.CornerDensity = In[35];
	S.Preview.MaxPoints = FMath::Clamp(FMath::RoundToInt(In[36]), 1000, 80000);
	S.PreviewMode = static_cast<ERRFGIPreviewMode>(FMath::Clamp(FMath::RoundToInt(In[37]), 0, 3));
	S.bShowBakePreview = In[38] >= 0.5f;
	S.Preview.EmptyDensity = In[39];
}

inline bool RRFGIParseBakeBlob(const TArray<uint8>& Blob, int32& OutDim, int32& OutCount, int32& OutHeaderBytes, FBox& OutBounds)
{
	OutDim = 0;
	OutCount = 0;
	OutHeaderBytes = 0;
	OutBounds = FBox(ForceInit);
	if (Blob.Num() < RRFGIBakeHeaderV1Bytes)
	{
		return false;
	}

	uint32 Header[3] = { 0, 0, 0 };
	FMemory::Memcpy(Header, Blob.GetData(), sizeof(Header));
	if (Header[1] < 8)
	{
		return false;
	}

	OutDim = static_cast<int32>(Header[1]);
	OutCount = static_cast<int32>(Header[2]);
	if (Header[0] == RRFGIBakeMagicV4)
	{
		if (Blob.Num() < RRFGIBakeDenseHeaderBytes || OutCount <= 0)
		{
			return false;
		}
		float MinMax[6] = {};
		FMemory::Memcpy(MinMax, Blob.GetData() + 12, sizeof(MinMax));
		OutBounds = FBox(
			FVector(MinMax[0], MinMax[1], MinMax[2]),
			FVector(MinMax[3], MinMax[4], MinMax[5]));
		OutHeaderBytes = RRFGIBakeDenseHeaderBytes;
		uint32 PackedBytes = 0;
		FMemory::Memcpy(&PackedBytes, Blob.GetData() + RRFGIBakeHeaderV3Bytes + 4, sizeof(PackedBytes));
		return PackedBytes > 0 && Blob.Num() >= OutHeaderBytes + static_cast<int32>(PackedBytes);
	}
	if (OutCount == 0)
	{
		return false;
	}
	if (Header[0] == RRFGIBakeMagicV3)
	{
		if (Blob.Num() < RRFGIBakeHeaderV3Bytes)
		{
			return false;
		}
		float MinMax[6] = {};
		FMemory::Memcpy(MinMax, Blob.GetData() + 12, sizeof(MinMax));
		OutBounds = FBox(
			FVector(MinMax[0], MinMax[1], MinMax[2]),
			FVector(MinMax[3], MinMax[4], MinMax[5]));
		OutHeaderBytes = RRFGIBakeHeaderV3Bytes;
	}
	else if (Header[0] == RRFGIBakeMagicV2)
	{
		if (Blob.Num() < RRFGIBakeHeaderV2Bytes)
		{
			return false;
		}
		float MinMax[6] = {};
		FMemory::Memcpy(MinMax, Blob.GetData() + 12, sizeof(MinMax));
		OutBounds = FBox(
			FVector(MinMax[0], MinMax[1], MinMax[2]),
			FVector(MinMax[3], MinMax[4], MinMax[5]));
		OutHeaderBytes = RRFGIBakeHeaderV2Bytes;
	}
	else if (Header[0] == RRFGIBakeMagicV1)
	{
		OutHeaderBytes = RRFGIBakeHeaderV1Bytes;
	}
	else
	{
		return false;
	}

	return Blob.Num() >= OutHeaderBytes + OutCount * RRFGIBakeVoxelBytes;
}

inline bool RRFGIReadStoredState(const TArray<uint8>& Blob, FRRFGIStoredVolumeState& OutState)
{
	int32 Dim = 0;
	int32 Count = 0;
	int32 HeaderBytes = 0;
	FBox Bounds;
	if (!RRFGIParseBakeBlob(Blob, Dim, Count, HeaderBytes, Bounds) || HeaderBytes < RRFGIBakeHeaderV3Bytes)
	{
		return false;
	}

	float StateFloats[RRFGIBakeStateFloats] = {};
	FMemory::Memcpy(StateFloats, Blob.GetData() + RRFGIBakeHeaderV2Bytes, sizeof(StateFloats));
	RRFGIUnpackStoredState(StateFloats, OutState);

	ANSICHAR PathUtf8[RRFGIBakePathBytes + 1] = {};
	FMemory::Memcpy(PathUtf8, Blob.GetData() + RRFGIBakeHeaderV2Bytes + RRFGIBakeStateBytes, RRFGIBakePathBytes);
	const FString PathString = UTF8_TO_TCHAR(PathUtf8);
	OutState.AmbientHDRI = PathString.IsEmpty() ? FSoftObjectPath() : FSoftObjectPath(PathString);
	return true;
}

inline bool RRFGIIsDenseBakeBlob(const TArray<uint8>& Blob)
{
	if (Blob.Num() < 12)
	{
		return false;
	}
	uint32 Magic = 0;
	FMemory::Memcpy(&Magic, Blob.GetData(), sizeof(Magic));
	return Magic == RRFGIBakeMagicV4;
}

inline void RRFGIWriteBakeHeader(uint8* Dest, int32 Dim, int32 Count, const FBox& Bounds, const FRRFGIStoredVolumeState* State = nullptr, uint32 Magic = RRFGIBakeMagicV3)
{
	const uint32 Header[3] = { Magic, static_cast<uint32>(Dim), static_cast<uint32>(Count) };
	FMemory::Memcpy(Dest, Header, sizeof(Header));
	const float MinMax[6] = {
		static_cast<float>(Bounds.Min.X), static_cast<float>(Bounds.Min.Y), static_cast<float>(Bounds.Min.Z),
		static_cast<float>(Bounds.Max.X), static_cast<float>(Bounds.Max.Y), static_cast<float>(Bounds.Max.Z)
	};
	FMemory::Memcpy(Dest + 12, MinMax, sizeof(MinMax));

	float StateFloats[RRFGIBakeStateFloats] = {};
	ANSICHAR PathUtf8[RRFGIBakePathBytes] = {};
	if (State)
	{
		RRFGIPackStoredState(StateFloats, *State);
		const FTCHARToUTF8 Utf8(*State->AmbientHDRI.ToString());
		const int32 CopyLen = FMath::Min(Utf8.Length(), RRFGIBakePathBytes - 1);
		if (CopyLen > 0)
		{
			FMemory::Memcpy(PathUtf8, Utf8.Get(), CopyLen);
		}
	}
	FMemory::Memcpy(Dest + RRFGIBakeHeaderV2Bytes, StateFloats, sizeof(StateFloats));
	FMemory::Memcpy(Dest + RRFGIBakeHeaderV2Bytes + RRFGIBakeStateBytes, PathUtf8, sizeof(PathUtf8));
}

inline void RRFGIEnsureV3Blob(TArray<uint8>& Blob, const FBox& Bounds, const FRRFGIStoredVolumeState& State)
{
	int32 Dim = 0;
	int32 Count = 0;
	int32 HeaderBytes = 0;
	FBox OldBounds;
	if (!RRFGIParseBakeBlob(Blob, Dim, Count, HeaderBytes, OldBounds))
	{
		return;
	}

	const FBox UseBounds = Bounds.IsValid ? Bounds : OldBounds;
	if (RRFGIIsDenseBakeBlob(Blob))
	{
		uint32 Sizes[2] = { 0, 0 };
		FMemory::Memcpy(Sizes, Blob.GetData() + RRFGIBakeHeaderV3Bytes, sizeof(Sizes));
		TArray<uint8> Payload;
		Payload.Append(Blob.GetData() + RRFGIBakeDenseHeaderBytes, Blob.Num() - RRFGIBakeDenseHeaderBytes);
		Blob.SetNumUninitialized(RRFGIBakeDenseHeaderBytes + Payload.Num());
		RRFGIWriteBakeHeader(Blob.GetData(), Dim, Count, UseBounds, &State, RRFGIBakeMagicV4);
		FMemory::Memcpy(Blob.GetData() + RRFGIBakeHeaderV3Bytes, Sizes, sizeof(Sizes));
		if (Payload.Num() > 0)
		{
			FMemory::Memcpy(Blob.GetData() + RRFGIBakeDenseHeaderBytes, Payload.GetData(), Payload.Num());
		}
		return;
	}

	const int32 VoxelBytes = Count * RRFGIBakeVoxelBytes;
	TArray<uint8> Voxels;
	Voxels.Append(Blob.GetData() + HeaderBytes, VoxelBytes);
	Blob.SetNumUninitialized(RRFGIBakeHeaderV3Bytes + VoxelBytes);
	RRFGIWriteBakeHeader(Blob.GetData(), Dim, Count, UseBounds, &State);
	if (VoxelBytes > 0)
	{
		FMemory::Memcpy(Blob.GetData() + RRFGIBakeHeaderV3Bytes, Voxels.GetData(), VoxelBytes);
	}
}

bool RRFGIRunGpuBake(
	UWorld* World,
	AActor* IgnoreActor,
	const FBox& WorldBounds,
	const FRRFGIBakeSettings& Settings,
	const FRRFGIPackedLight* Lights,
	int32 LightCount,
	const FLinearColor& SkyColor,
	FTextureRHIRef& OutIrradianceRHI,
	FTextureRHIRef& OutVisibilityRHI,
	const FVector3f& BounceStrength = FVector3f(0.45f, 0.32f, 0.18f),
	const TArray<FBox>& BlockBoxes = TArray<FBox>());

bool RRFGIReadbackGpuBake(
	FTextureRHIRef IrradianceRHI,
	FTextureRHIRef VisibilityRHI,
	int32 Dim,
	const FBox& WorldBounds,
	TArray<uint8>& OutBlob);

bool RRFGIReadbackDenseVolume(
	FTextureRHIRef IrradianceRHI,
	FTextureRHIRef VisibilityRHI,
	int32 Dim,
	TArray<FFloat16Color>& OutIrradiance,
	TArray<FFloat16Color>& OutVisibility);

bool RRFGIPackDenseBake(
	const TArray<FFloat16Color>& Irradiance,
	const TArray<FFloat16Color>& Visibility,
	int32 Dim,
	const FBox& WorldBounds,
	const FRRFGIStoredVolumeState& State,
	TArray<uint8>& OutBlob);

bool RRFGIUnpackDenseBake(
	const TArray<uint8>& Blob,
	TArray<FFloat16Color>& OutIrradiance,
	TArray<FFloat16Color>& OutVisibility,
	int32& OutDim,
	FBox& OutBounds);

bool RRFGIRestoreGpuBake(
	const TArray<uint8>& Blob,
	FTextureRHIRef& OutIrradianceRHI,
	FTextureRHIRef& OutVisibilityRHI);

bool RRFGIAreGpuRestoreShadersReady();

void RRFGIEnqueuePreviewReadback(
	FTextureRHIRef IrradianceRHI,
	FTextureRHIRef VisibilityRHI,
	int32 Dim,
	TSharedPtr<FRHIGPUBufferReadback>& OutIrrReadback,
	TSharedPtr<FRHIGPUBufferReadback>& OutVisReadback,
	int32& OutPreviewDim,
	int32& OutPreviewCount);
