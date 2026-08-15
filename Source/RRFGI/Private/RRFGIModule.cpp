#include "RRFGIModule.h"
#include "RRFGIViewExtension.h"
#include "RRFGISettings.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "SceneViewExtension.h"
#include "Modules/ModuleManager.h"

#define LOCTEXT_NAMESPACE "FRRFGIModule"

void FRRFGIModule::StartupModule()
{
	ViewExtension = FSceneViewExtensions::NewExtension<FRRFGIViewExtension>();
}

void FRRFGIModule::ShutdownModule()
{
	ViewExtension.Reset();
}

void FRRFGIModule::RegisterSettings()
{
}

void FRRFGIModule::UnregisterSettings()
{
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FRRFGIModule, RRFGI)
