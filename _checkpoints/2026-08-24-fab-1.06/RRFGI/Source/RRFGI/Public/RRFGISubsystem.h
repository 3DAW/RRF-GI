// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "RRFGISubsystem.generated.h"

class ARRFGIVolume;
class ARRFGIRegionVolume;
class ARRFGIDetailVolume;
class ARRFGIBlockVolume;
class ARRFGIBeaconVolume;

UCLASS()
class RRFGI_API URRFGISubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickable() const override { return !IsTemplate(); }
	virtual bool IsTickableInEditor() const override { return true; }
	virtual bool IsTickableWhenPaused() const override { return true; }
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	void RegisterVolume(ARRFGIVolume* Volume);
	void UnregisterVolume(ARRFGIVolume* Volume);
	void RegisterRegion(ARRFGIRegionVolume* Region);
	void UnregisterRegion(ARRFGIRegionVolume* Region);
	bool HasEnabledVolume() const;
	void RestorePendingVolumes();

	const TArray<TWeakObjectPtr<ARRFGIVolume>>& GetVolumes() const { return Volumes; }
	const TArray<TWeakObjectPtr<ARRFGIDetailVolume>>& GetDetailVolumes() const { return DetailVolumes; }
	const TArray<TWeakObjectPtr<ARRFGIBlockVolume>>& GetBlockVolumes() const { return BlockVolumes; }
	const TArray<TWeakObjectPtr<ARRFGIBeaconVolume>>& GetBeaconVolumes() const { return BeaconVolumes; }

	static URRFGISubsystem* Get(const UWorld* World);

private:
	TArray<TWeakObjectPtr<ARRFGIVolume>> Volumes;
	TArray<TWeakObjectPtr<ARRFGIDetailVolume>> DetailVolumes;
	TArray<TWeakObjectPtr<ARRFGIBlockVolume>> BlockVolumes;
	TArray<TWeakObjectPtr<ARRFGIBeaconVolume>> BeaconVolumes;
};
