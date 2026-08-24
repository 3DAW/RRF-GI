// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIShadersModule.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "ShaderCore.h"
#include "Modules/ModuleManager.h"

void FRRFGIShadersModule::StartupModule()
{
	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("RRFGI"));
	if (Plugin.IsValid())
	{
		const FString ShaderDir = FPaths::Combine(Plugin->GetBaseDir(), TEXT("Shaders"));
		AddShaderSourceDirectoryMapping(TEXT("/Plugin/RRFGI"), ShaderDir);
	}
}

void FRRFGIShadersModule::ShutdownModule()
{
}

IMPLEMENT_MODULE(FRRFGIShadersModule, RRFGIShaders)
