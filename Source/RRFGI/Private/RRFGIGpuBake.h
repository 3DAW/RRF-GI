// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "RRFGITypes.h"
#include "RRFGISceneLights.h"
#include "RHIGPUReadback.h"

class UWorld;
class AActor;

bool RRFGIRunGpuBake(
	UWorld* World,
	AActor* IgnoreActor,
	const FBox& WorldBounds,
	const FRRFGIBakeSettings& Settings,
	const FRRFGIPackedLight* Lights,
	int32 LightCount,
	const FLinearColor& SkyColor,
	FTextureRHIRef& OutIrradianceRHI,
	FTextureRHIRef& OutVisibilityRHI);

bool RRFGIReadbackGpuBake(
	FTextureRHIRef IrradianceRHI,
	FTextureRHIRef VisibilityRHI,
	int32 Dim,
	TArray<uint8>& OutBlob);

void RRFGIEnqueuePreviewReadback(
	FTextureRHIRef IrradianceRHI,
	FTextureRHIRef VisibilityRHI,
	int32 Dim,
	TSharedPtr<FRHIGPUBufferReadback>& OutIrrReadback,
	TSharedPtr<FRHIGPUBufferReadback>& OutVisReadback,
	int32& OutPreviewDim,
	int32& OutPreviewCount);
