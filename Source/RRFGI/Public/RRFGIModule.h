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

	/** Recompile RRF-GI global shaders. bWait blocks (console only). Automatic paths must not wait. */
	void RecompileShadersForLowest(bool bWait = true);

private:
	void RegisterSettings();
	void UnregisterSettings();
	void RegisterViewExtension();
	void OnScalabilitySettingsChanged(const Scalability::FQualityLevels& QualityLevels);
	void QueueRecompileForLowest();
	bool TickQueuedRecompile(float DeltaTime);
	static bool IsLowestQuality(const Scalability::FQualityLevels& QualityLevels);

	TSharedPtr<FRRFGIViewExtension, ESPMode::ThreadSafe> ViewExtension;
	FDelegateHandle ScalabilityChangedHandle;
	FTSTicker::FDelegateHandle RecompileTickerHandle;
	bool bLastQualityWasLowest = false;
	bool bRecompileQueued = false;
};
