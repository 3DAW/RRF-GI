// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGISRRBRuntime.h"
#include "RRFGISRRBSettings.h"

namespace RRFGISRRB
{
	static FSRRBRuntimeState GRuntimeState;

	FSRRBRuntimeState& GetRuntimeState()
	{
		return GRuntimeState;
	}

	void ClearRuntimeState()
	{
		GRuntimeState = FSRRBRuntimeState();
		GRuntimeState.HashTableRHI.SafeRelease();
		GRuntimeState.HeaderBufferRHI.SafeRelease();
		GRuntimeState.PayloadBufferRHI.SafeRelease();
	}
}
