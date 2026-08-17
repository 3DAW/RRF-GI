// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGISubsystem.h"
#include "RRFGIVolume.h"
#include "RRFGIVolumeComponent.h"
#include "Engine/World.h"

void URRFGISubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
}

void URRFGISubsystem::Deinitialize()
{
	Volumes.Reset();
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
		if (Volume->ResponseField && !Volume->ResponseField->HasGpuData())
		{
			Volume->ResponseField->RestoreGpuFromSaved();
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
