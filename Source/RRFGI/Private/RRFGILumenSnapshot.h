// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Math/Float16Color.h"

class UWorld;
class AActor;

namespace RRFGILumenSnapshot
{
	bool IsCapturing();

	/** True while a Lumen snapshot capture is rendering so the view extension does not kill Lumen. */
	struct FCaptureScope
	{
		FCaptureScope();
		~FCaptureScope();
	};

	bool Capture(
		UWorld* World,
		AActor* IgnoreActor,
		const FBox& WorldBounds,
		int32 Dim,
		TArray<FFloat16Color>& OutIrradiance,
		TArray<FFloat16Color>& OutVisibility);
}
