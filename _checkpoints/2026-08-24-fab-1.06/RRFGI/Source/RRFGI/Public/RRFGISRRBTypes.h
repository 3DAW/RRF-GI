// Copyright 2026 3DAW. All Rights Reserved.
// GPU Sparse Residual Radiance Bricks — isolated experimental types (SRRB prefix).

#pragma once

#include "CoreMinimal.h"

static constexpr int32 SRRB_BRICK_SIZE = 8;
static constexpr int32 SRRB_CELLS_PER_BRICK = 512;
static constexpr int32 SRRB_DEFAULT_MAX_BRICKS = 4096;
static constexpr int32 SRRB_HASH_TABLE_SIZE = 8192;
static constexpr uint32 SRRB_DATA_VERSION = 1;
static constexpr uint32 SRRB_INVALID_BRICK = 0xFFFFFFFFu;

#pragma pack(push, 1)
struct FSRRBBrickHeader
{
	FIntVector BrickCoord = FIntVector::ZeroValue;
	uint32 PayloadOffset = 0;
	uint32 PayloadByteSize = 0;
	uint32 ActiveSampleCount = 0;
	uint32 Flags = 0;
	FVector3f Bias = FVector3f::ZeroVector;
	FVector3f Scale = FVector3f(1.0f, 1.0f, 1.0f);
};

struct FSRRBCompressedSample
{
	uint16 LocalCellIndex = 0;
	int8 ResidualR = 0;
	int8 ResidualG = 0;
	int8 ResidualB = 0;
	uint8 Flags = 0;
};
#pragma pack(pop)

struct FSRRBGpuBuildStats
{
	uint32 CandidateSamples = 0;
	uint32 KeptSamples = 0;
	uint32 AllocatedBricks = 0;
	uint32 ActiveSamples = 0;
	uint32 PayloadBytes = 0;
	uint32 RawEstimateBytes = 0;
	float CompressionRatio = 0.0f;
	float GpuMaxReconstructionError = 0.0f;
	float GpuMeanReconstructionError = 0.0f;
	uint32 HashTableOverflow = 0;
	uint32 PayloadOverflow = 0;
};

struct FSRRBBuildSettings
{
	float ErrorThreshold = 0.03f;
	int32 MaxBricks = SRRB_DEFAULT_MAX_BRICKS;
	int32 MaxPayloadMB = 64;
	float MaxResidual = 8.0f;
	bool bValidateOnly = true;
	bool bLogStats = true;
	bool bSyntheticTest = false;
};

struct FSRRBSerializedHeader
{
	uint32 DataVersion = SRRB_DATA_VERSION;
	FVector3f BrickWorldSize = FVector3f::ZeroVector;
	FIntVector BrickResolution = FIntVector::ZeroValue;
	uint32 BrickCount = 0;
	uint32 HashTableDwords = 0;
	uint32 PayloadBytes = 0;
	uint64 SourceGeometryHash = 0;
	uint64 SourceLightHash = 0;
	uint64 RrfSettingsHash = 0;
	uint64 SrrbSettingsHash = 0;
	uint64 PluginVersionHash = 0;
};

struct FSRRBRuntimeState
{
	bool bAvailable = false;
	bool bStale = false;
	FVector3f BrickWorldMin = FVector3f::ZeroVector;
	FVector3f BrickWorldSize = FVector3f(100.0f, 100.0f, 100.0f);
	float RuntimeBlend = 0.0f;
	FTextureRHIRef HashTableRHI;
	FTextureRHIRef HeaderBufferRHI;
	FTextureRHIRef PayloadBufferRHI;
	uint32 BrickCount = 0;
};
