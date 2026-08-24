// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGISRRBSerialization.h"
#include "RRFGISRRBValidation.h"

namespace RRFGISRRB
{
	bool SerializeBuildResult(const FSRRBGpuBuildStats& Stats, const FSRRBBuildSettings& Settings, TArray<uint8>& OutBlob)
	{
		FSRRBSerializedHeader Header;
		Header.BrickResolution = FIntVector(SRRB_BRICK_SIZE, SRRB_BRICK_SIZE, SRRB_BRICK_SIZE);
		Header.BrickCount = Stats.AllocatedBricks;
		Header.PayloadBytes = Stats.PayloadBytes;
		Header.SrrbSettingsHash = GetTypeHash(Settings.ErrorThreshold);
		OutBlob.SetNumUninitialized(sizeof(FSRRBSerializedHeader) + Stats.PayloadBytes);
		FMemory::Memcpy(OutBlob.GetData(), &Header, sizeof(FSRRBSerializedHeader));
		return true;
	}

	bool LoadRuntimeFromBlob(const TArray<uint8>& Blob, FSRRBRuntimeState& OutRuntime, FString& OutReason)
	{
		if (!ValidateSerializedBlob(Blob, OutReason))
		{
			UE_LOG(LogTemp, Warning, TEXT("[SRRB] Disabled/missing/stale/invalid: using baseline RRF-GI only. (%s)"), *OutReason);
			OutRuntime.bAvailable = false;
			return false;
		}
		const FSRRBSerializedHeader* Header = reinterpret_cast<const FSRRBSerializedHeader*>(Blob.GetData());
		OutRuntime.bAvailable = true;
		OutRuntime.BrickCount = Header->BrickCount;
		OutRuntime.RuntimeBlend = 0.0f;
		return true;
	}
}
