// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "Modules/ModuleManager.h"

class FRRFGIViewExtension;

namespace Scalability
{
	struct FQualityLevels;
}

class FRRFGIModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

	static FRRFGIModule& Get()
	{
		return FModuleManager::LoadModuleChecked<FRRFGIModule>("RRFGI");
	}

	TSharedPtr<FRRFGIViewExtension, ESPMode::ThreadSafe> GetViewExtension() const
	{
		return ViewExtension;
	}

	/** Recompile RRF-GI global shaders, flush bound states, and reset GI history. */
	void RecompileShadersForLowest();

private:
	void RegisterSettings();
	void UnregisterSettings();
	void RegisterViewExtension();
	void OnScalabilitySettingsChanged(const Scalability::FQualityLevels& QualityLevels);
	void OnPostWorldInitialization(UWorld* World, const UWorld::InitializationValues IVS);
	void QueueRecompileForLowest();
	bool TickQueuedRecompile(float DeltaTime);
	static bool IsLowestQuality(const Scalability::FQualityLevels& QualityLevels);

	TSharedPtr<FRRFGIViewExtension, ESPMode::ThreadSafe> ViewExtension;
	FDelegateHandle ScalabilityChangedHandle;
	FDelegateHandle WorldInitHandle;
	FTSTicker::FDelegateHandle RecompileTickerHandle;
	bool bLastQualityWasLowest = false;
	bool bRecompileQueued = false;
};
