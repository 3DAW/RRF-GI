// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGISubsystem.h"
#include "RRFGIVolume.h"
#include "RRFGIVolumeComponent.h"
#include "RRFGIRegionVolume.h"
#include "Engine/World.h"

void URRFGISubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
}

void URRFGISubsystem::Deinitialize()
{
	Volumes.Reset();
	DetailVolumes.Reset();
	BlockVolumes.Reset();
	BeaconVolumes.Reset();
	Super::Deinitialize();
}

void URRFGISubsystem::RestorePendingVolumes()
{
	for (int32 Index = Volumes.Num() - 1; Index >= 0; --Index)
	{
		ARRFGIVolume* Volume = Volumes[Index].Get();
		if (!Volume)
		{
			Volumes.RemoveAtSwap(Index);
			continue;
		}
		if (Volume->ResponseField)
		{
			Volume->ResponseField->PollPendingGpuUpload();
			if (!Volume->ResponseField->HasGpuData())
			{
				Volume->ResponseField->RestoreGpuFromSaved();
			}
		}
	}

	for (int32 Index = DetailVolumes.Num() - 1; Index >= 0; --Index)
	{
		ARRFGIDetailVolume* Detail = DetailVolumes[Index].Get();
		if (!Detail)
		{
			DetailVolumes.RemoveAtSwap(Index);
			continue;
		}
		if (Detail->ResponseField)
		{
			Detail->ResponseField->PollPendingGpuUpload();
			if (!Detail->ResponseField->HasGpuData())
			{
				Detail->ResponseField->RestoreGpuFromSaved();
			}
		}
	}
}

void URRFGISubsystem::Tick(float DeltaTime)
{
	RestorePendingVolumes();
}

TStatId URRFGISubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(URRFGISubsystem, STATGROUP_Tickables);
}

bool URRFGISubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game
		|| WorldType == EWorldType::PIE
		|| WorldType == EWorldType::Editor;
}

void URRFGISubsystem::RegisterVolume(ARRFGIVolume* Volume)
{
	if (!Volume)
	{
		return;
	}

	bool bAlreadyRegistered = false;
	for (const TWeakObjectPtr<ARRFGIVolume>& Existing : Volumes)
	{
		if (Existing.Get() == Volume)
		{
			bAlreadyRegistered = true;
			break;
		}
	}
	if (!bAlreadyRegistered)
	{
		Volumes.Add(Volume);
	}

	if (Volume->ResponseField)
	{
		Volume->ResponseField->RequestGpuRestore();
	}
}

void URRFGISubsystem::UnregisterVolume(ARRFGIVolume* Volume)
{
	Volumes.RemoveAll([Volume](const TWeakObjectPtr<ARRFGIVolume>& Existing)
	{
		return !Existing.IsValid() || Existing.Get() == Volume;
	});
}

template <typename T>
static void RRFGIAddUniqueWeak(TArray<TWeakObjectPtr<T>>& List, T* Item)
{
	if (!Item)
	{
		return;
	}
	for (const TWeakObjectPtr<T>& Existing : List)
	{
		if (Existing.Get() == Item)
		{
			return;
		}
	}
	List.Add(Item);
}

void URRFGISubsystem::RegisterRegion(ARRFGIRegionVolume* Region)
{
	if (ARRFGIDetailVolume* Detail = Cast<ARRFGIDetailVolume>(Region))
	{
		RRFGIAddUniqueWeak(DetailVolumes, Detail);
		if (Detail->ResponseField)
		{
			Detail->ResponseField->RequestGpuRestore();
		}
		return;
	}
	if (ARRFGIBlockVolume* Block = Cast<ARRFGIBlockVolume>(Region))
	{
		RRFGIAddUniqueWeak(BlockVolumes, Block);
		return;
	}
	if (ARRFGIBeaconVolume* Beacon = Cast<ARRFGIBeaconVolume>(Region))
	{
		RRFGIAddUniqueWeak(BeaconVolumes, Beacon);
	}
}

void URRFGISubsystem::UnregisterRegion(ARRFGIRegionVolume* Region)
{
	if (ARRFGIDetailVolume* Detail = Cast<ARRFGIDetailVolume>(Region))
	{
		DetailVolumes.RemoveAll([Detail](const TWeakObjectPtr<ARRFGIDetailVolume>& Existing)
		{
			return !Existing.IsValid() || Existing.Get() == Detail;
		});
		return;
	}
	if (ARRFGIBlockVolume* Block = Cast<ARRFGIBlockVolume>(Region))
	{
		BlockVolumes.RemoveAll([Block](const TWeakObjectPtr<ARRFGIBlockVolume>& Existing)
		{
			return !Existing.IsValid() || Existing.Get() == Block;
		});
		return;
	}
	if (ARRFGIBeaconVolume* Beacon = Cast<ARRFGIBeaconVolume>(Region))
	{
		BeaconVolumes.RemoveAll([Beacon](const TWeakObjectPtr<ARRFGIBeaconVolume>& Existing)
		{
			return !Existing.IsValid() || Existing.Get() == Beacon;
		});
	}
}

bool URRFGISubsystem::HasEnabledVolume() const
{
	for (const TWeakObjectPtr<ARRFGIVolume>& WeakVolume : Volumes)
	{
		if (const ARRFGIVolume* Volume = WeakVolume.Get())
		{
			if (Volume->bEnabled && Volume->ResponseField && Volume->ResponseField->HasGpuData())
			{
				return true;
			}
		}
	}
	return false;
}

URRFGISubsystem* URRFGISubsystem::Get(const UWorld* World)
{
	return World ? World->GetSubsystem<URRFGISubsystem>() : nullptr;
}
