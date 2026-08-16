// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UWorld;

struct FRRFGIPackedLight
{
	FVector4f PosRadius = FVector4f::Zero();
	FVector4f ColorSpot = FVector4f::Zero();
	FVector4f DirType = FVector4f::Zero();
};

int32 RRFGIGatherSceneLights(const UWorld* World, FRRFGIPackedLight* OutLights, int32 MaxLights, float BounceScale);

/** Matches RRFGIEvaluate.usf LightAttenuation. OutL is the unit vector toward the light. */
float RRFGIPackedLightAttenuation(const FRRFGIPackedLight& Light, const FVector3f& WorldPos, FVector3f& OutL);
