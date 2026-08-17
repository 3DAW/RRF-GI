// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "RRFGISubsystem.generated.h"

class ARRFGIVolume;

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
	bool HasEnabledVolume() const;
	void RestorePendingVolumes();

	const TArray<TWeakObjectPtr<ARRFGIVolume>>& GetVolumes() const { return Volumes; }

	static URRFGISubsystem* Get(const UWorld* World);

private:
	TArray<TWeakObjectPtr<ARRFGIVolume>> Volumes;
};
