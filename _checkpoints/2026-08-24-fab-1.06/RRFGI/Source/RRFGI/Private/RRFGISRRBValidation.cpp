// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGISRRBValidation.h"
#include "RRFGISRRBTypes.h"

namespace RRFGISRRB
{
	bool ValidateSerializedBlob(const TArray<uint8>& Blob, FString& OutReason)
	{
		if (Blob.Num() < sizeof(FSRRBSerializedHeader))
		{
			OutReason = TEXT("Blob too small for SRRB header.");
			return false;
		}
		const FSRRBSerializedHeader* Header = reinterpret_cast<const FSRRBSerializedHeader*>(Blob.GetData());
		if (Header->DataVersion != SRRB_DATA_VERSION)
		{
			OutReason = TEXT("Unsupported SRRB data version.");
			return false;
		}
		if (Header->BrickResolution.X != SRRB_BRICK_SIZE)
		{
			OutReason = TEXT("Invalid brick resolution (must be 8).");
			return false;
		}
		const int32 ExpectedMin = sizeof(FSRRBSerializedHeader) + static_cast<int32>(Header->PayloadBytes);
		if (Blob.Num() < ExpectedMin)
		{
			OutReason = TEXT("Payload bounds exceed blob size.");
			return false;
		}
		return true;
	}
}
