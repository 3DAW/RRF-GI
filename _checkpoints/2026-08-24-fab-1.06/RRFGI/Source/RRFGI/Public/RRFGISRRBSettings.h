// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "RRFGISRRBTypes.h"

namespace RRFGISRRB
{
	void RegisterConsoleVariables();
	bool IsEnabled();
	int32 GetDebugMode();
	FSRRBBuildSettings GetBuildSettings();
	float GetRuntimeBlend();
}
