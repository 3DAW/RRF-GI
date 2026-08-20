// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIModule.h"
#include "RRFGIViewExtension.h"
#include "RRFGIVolume.h"
#include "Misc/CoreDelegates.h"
#include "SceneViewExtension.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "UObject/UObjectIterator.h"

#define LOCTEXT_NAMESPACE "FRRFGIModule"

static FAutoConsoleCommand GCaptureRRFGIVolumes(
	TEXT("r.RRFGI.Capture"),
	TEXT("Capture fallback response fields for all RRF-GI volumes in editor/PIE/game worlds."),
	FConsoleCommandDelegate::CreateLambda([]()
	{
		int32 Count = 0;
		for (TObjectIterator<ARRFGIVolume> It; It; ++It)
		{
			ARRFGIVolume* Volume = *It;
			UWorld* World = Volume ? Volume->GetWorld() : nullptr;
			if (!World)
			{
				continue;
			}
			if (World->WorldType != EWorldType::Editor && World->WorldType != EWorldType::PIE && World->WorldType != EWorldType::Game)
			{
				continue;
			}
			Volume->CaptureFallbackField();
			++Count;
		}
		UE_LOG(LogTemp, Display, TEXT("RRF-GI: captured %d volume(s). r.RRFGI.Visualize 1 shows GI only."), Count);
	}));

void FRRFGIModule::StartupModule()
{
	if (GEngine)
	{
		RegisterViewExtension();
	}
	else
	{
		FCoreDelegates::GetOnPostEngineInit().AddRaw(this, &FRRFGIModule::RegisterViewExtension);
	}
}

void FRRFGIModule::ShutdownModule()
{
	FCoreDelegates::GetOnPostEngineInit().RemoveAll(this);
	ViewExtension.Reset();
}

void FRRFGIModule::RegisterViewExtension()
{
	if (!ViewExtension.IsValid())
	{
		ViewExtension = FSceneViewExtensions::NewExtension<FRRFGIViewExtension>();
	}
}

void FRRFGIModule::RegisterSettings()
{
}

void FRRFGIModule::UnregisterSettings()
{
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FRRFGIModule, RRFGI)
