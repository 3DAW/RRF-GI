// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "RRFGISRRBTypes.h"

namespace RRFGISRRB
{
	bool SerializeBuildResult(const FSRRBGpuBuildStats& Stats, const FSRRBBuildSettings& Settings, TArray<uint8>& OutBlob);
	bool LoadRuntimeFromBlob(const TArray<uint8>& Blob, FSRRBRuntimeState& OutRuntime, FString& OutReason);
}
