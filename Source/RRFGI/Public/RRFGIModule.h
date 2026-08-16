// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

class FRRFGIViewExtension;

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

private:
	void RegisterSettings();
	void UnregisterSettings();
	void RegisterViewExtension();

	TSharedPtr<FRRFGIViewExtension, ESPMode::ThreadSafe> ViewExtension;
};
