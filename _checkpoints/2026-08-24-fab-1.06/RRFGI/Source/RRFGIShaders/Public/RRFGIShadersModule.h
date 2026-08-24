// Copyright 2026 3DAW. All Rights Reserved.

#pragma once

#include "Modules/ModuleManager.h"

class FRRFGIShadersModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
};
