// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIModule.h"
#include "RRFGIViewExtension.h"
#include "RRFGIVolume.h"
#include "RRFGISRRBSettings.h"
#include "RRFGISRRBBuilder.h"
#include "Misc/CoreDelegates.h"
#include "SceneViewExtension.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProperties.h"
#include "UObject/UObjectIterator.h"
#include "Scalability.h"
#include "Shader.h"
#include "ShaderCore.h"
#include "ShaderCompiler.h"
#include "RenderingThread.h"
#include "RHI.h"
#include "Materials/MaterialInterface.h"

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

static FAutoConsoleCommand GRecompileRRFGIShaders(
	TEXT("r.RRFGI.RecompileShaders"),
	TEXT("Recompile RRF-GI global shaders and reset GI history. Also runs on Lowest switch and map load."),
	FConsoleCommandDelegate::CreateLambda([]()
	{
		if (FModuleManager::Get().IsModuleLoaded(TEXT("RRFGI")))
		{
			FRRFGIModule::Get().RecompileShadersForLowest();
		}
	}));

static FAutoConsoleCommand GSRRBBuildTest(
	TEXT("r.RRFGI.SRRB.BuildTest"),
	TEXT("Run isolated GPU SRRB synthetic build test (phases 1-2-validate). Does not modify baseline RRF-GI."),
	FConsoleCommandDelegate::CreateLambda([]()
	{
		ENQUEUE_RENDER_COMMAND(SRRBBuildTest)(
			[](FRHICommandListImmediate& RHICmdList)
			{
				RRFGISRRB::RunSyntheticBuildTest(RHICmdList);
			});
	}));

bool FRRFGIModule::IsLowestQuality(const Scalability::FQualityLevels& QualityLevels)
{
	return QualityLevels.GlobalIlluminationQuality <= 0
		|| QualityLevels.PostProcessQuality <= 0
		|| QualityLevels.ShadowQuality <= 0;
}

void FRRFGIModule::StartupModule()
{
	RRFGISRRB::RegisterConsoleVariables();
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
	FWorldDelegates::OnPostWorldInitialization.RemoveAll(this);
	if (ScalabilityChangedHandle.IsValid())
	{
		Scalability::OnScalabilitySettingsChanged.Remove(ScalabilityChangedHandle);
		ScalabilityChangedHandle.Reset();
	}
	if (RecompileTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(RecompileTickerHandle);
		RecompileTickerHandle.Reset();
	}
	bRecompileQueued = false;
	ViewExtension.Reset();
}

void FRRFGIModule::RegisterViewExtension()
{
	if (!ViewExtension.IsValid())
	{
		ViewExtension = FSceneViewExtensions::NewExtension<FRRFGIViewExtension>();
	}

	if (!ScalabilityChangedHandle.IsValid())
	{
		bLastQualityWasLowest = IsLowestQuality(Scalability::GetQualityLevels());
		ScalabilityChangedHandle = Scalability::OnScalabilitySettingsChanged.AddRaw(
			this, &FRRFGIModule::OnScalabilitySettingsChanged);
	}

	if (!WorldInitHandle.IsValid())
	{
		WorldInitHandle = FWorldDelegates::OnPostWorldInitialization.AddRaw(
			this, &FRRFGIModule::OnPostWorldInitialization);
	}

#if WITH_EDITOR
	// Plugin .usf edits do not invalidate DDC automatically — flush once at editor start
	// so composite/evaluate pick up Lowest-path changes instead of stale cached bytecode.
	static bool bStartupShaderFlushDone = false;
	if (!bStartupShaderFlushDone && !FPlatformProperties::RequiresCookedData())
	{
		bStartupShaderFlushDone = true;
		UE_LOG(LogTemp, Display, TEXT("RRF-GI: editor startup — flushing GI shaders."));
		QueueRecompileForLowest();
	}
#endif
}

void FRRFGIModule::OnPostWorldInitialization(UWorld* World, const UWorld::InitializationValues /*IVS*/)
{
	if (!World)
	{
		return;
	}
	if (World->WorldType != EWorldType::Editor
		&& World->WorldType != EWorldType::PIE
		&& World->WorldType != EWorldType::Game)
	{
		return;
	}

	bLastQualityWasLowest = IsLowestQuality(Scalability::GetQualityLevels());
	if (bLastQualityWasLowest)
	{
		UE_LOG(LogTemp, Display, TEXT("RRF-GI: map load on Lowest — recompiling GI shaders."));
		QueueRecompileForLowest();
	}
}

void FRRFGIModule::OnScalabilitySettingsChanged(const Scalability::FQualityLevels& QualityLevels)
{
	const bool bLowest = IsLowestQuality(QualityLevels);
	const bool bSwitchedToLowest = bLowest && !bLastQualityWasLowest;
	bLastQualityWasLowest = bLowest;
	if (bSwitchedToLowest)
	{
		UE_LOG(LogTemp, Display, TEXT("RRF-GI: switched to Lowest — recompiling GI shaders."));
		QueueRecompileForLowest();
	}
}

void FRRFGIModule::QueueRecompileForLowest()
{
	if (bRecompileQueued)
	{
		return;
	}
	bRecompileQueued = true;
	if (RecompileTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(RecompileTickerHandle);
	}
	// Wait a tick so SceneColorFormat / GBuffer CVars from Lowest are applied first.
	RecompileTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateRaw(this, &FRRFGIModule::TickQueuedRecompile), 0.15f);
}

bool FRRFGIModule::TickQueuedRecompile(float /*DeltaTime*/)
{
	bRecompileQueued = false;
	RecompileTickerHandle.Reset();
	RecompileShadersForLowest();
	return false;
}

void FRRFGIModule::RecompileShadersForLowest()
{
#if WITH_EDITOR
	if (!FPlatformProperties::RequiresCookedData())
	{
		TArray<const FShaderType*> Types;
		for (TLinkedList<FShaderType*>::TIterator It(FShaderType::GetTypeList()); It; It.Next())
		{
			const FShaderType* Type = *It;
			if (Type && Type->GetGlobalShaderType())
			{
				const FString TypeName(Type->GetName());
				if (TypeName.Contains(TEXT("FRRFGI")) || TypeName.Contains(TEXT("FSRRB")))
				{
					Types.Add(Type);
				}
			}
		}

		if (Types.Num() > 0)
		{
			FlushShaderFileCache();
			FlushRenderingCommands();

			const TArray<const FShaderPipelineType*> Pipelines;
			UMaterialInterface::IterateOverActiveFeatureLevels([&](ERHIFeatureLevel::Type InFeatureLevel)
			{
				const EShaderPlatform ShaderPlatform = GShaderPlatformForFeatureLevel[InFeatureLevel];
				BeginRecompileGlobalShaders(Types, Pipelines, ShaderPlatform);
				FinishRecompileGlobalShaders();
			});

			UE_LOG(LogTemp, Display, TEXT("RRF-GI: recompiled %d global shader(s)."), Types.Num());
		}
		else
		{
			UE_LOG(LogTemp, Warning, TEXT("RRF-GI: no global shader types found to recompile."));
		}
	}
#endif

	if (ViewExtension.IsValid())
	{
		ViewExtension->BeginPostBakeWarmup(48);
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
