// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIRegionVolume.h"
#include "RRFGIVolume.h"
#include "RRFGIVolumeComponent.h"
#include "RRFGISubsystem.h"
#include "Components/BrushComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/Polys.h"
#include "UObject/UObjectIterator.h"
#include "Model.h"

#if WITH_EDITOR
#include "Builders/CubeBuilder.h"
#include "BSPOps.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogRRFGIRegion, Log, All);

namespace
{
	void RRFGIPrepareDetailBake(FRRFGIBakeSettings& Settings, const FBox& Box)
	{
		const int32 ParentRes = FMath::Max(Settings.Resolution, 8);
		const FVector Size = Box.GetSize();
		const float MaxCm = FMath::Max3(
			FMath::Abs(static_cast<float>(Size.X)),
			FMath::Abs(static_cast<float>(Size.Y)),
			FMath::Abs(static_cast<float>(Size.Z)));
		// Denser than the parent: at least 2x requested cells, or ~1.5 cm in this box.
		const int32 DimFromSize = FMath::Clamp(FMath::RoundToInt(MaxCm / 1.5f), 64, RRFGI_MAX_SNAPSHOT_DIM);
		Settings.Resolution = FMath::Clamp(FMath::Max(ParentRes * 2, DimFromSize), 64, RRFGI_MAX_SNAPSHOT_DIM);
		if (Settings.MonteCarloSamples < 32)
		{
			Settings.MonteCarloSamples = 32;
		}
		Settings.bSurfaceVoxelsOnly = false;
		Settings.SurfaceShellCm = FMath::Clamp(Settings.SurfaceShellCm, 8.0f, 24.0f);
	}

	void RRFGIInitRegionBrush(AVolume* Volume, const FColor& Color)
	{
		if (!Volume)
		{
			return;
		}
		if (UBrushComponent* BrushComp = Volume->GetBrushComponent())
		{
			BrushComp->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
			BrushComp->bAlwaysCreatePhysicsState = false;
			BrushComp->SetGenerateOverlapEvents(false);
		}
#if WITH_EDITORONLY_DATA
		Volume->bColored = true;
		Volume->BrushColor = Color;
#endif
	}
}

ARRFGIRegionVolume::ARRFGIRegionVolume()
{
	PrimaryActorTick.bCanEverTick = false;
	RRFGIInitRegionBrush(this, FColor(180, 180, 180));
#if WITH_EDITORONLY_DATA
	bIsSpatiallyLoaded = false;
#endif
}

FBox ARRFGIRegionVolume::GetRegionBounds() const
{
	const FBox Box = GetBounds().GetBox();
	return Box.IsValid ? Box : FBox(ForceInit);
}

void ARRFGIRegionVolume::RegisterWithSubsystem()
{
	if (URRFGISubsystem* Subsystem = URRFGISubsystem::Get(GetWorld()))
	{
		Subsystem->RegisterRegion(this);
	}
}

void ARRFGIRegionVolume::UnregisterFromSubsystem()
{
	if (URRFGISubsystem* Subsystem = URRFGISubsystem::Get(GetWorld()))
	{
		Subsystem->UnregisterRegion(this);
	}
}

void ARRFGIRegionVolume::PostActorCreated()
{
	Super::PostActorCreated();
}

void ARRFGIRegionVolume::PostLoad()
{
	Super::PostLoad();
#if WITH_EDITOR
	if (GIsEditor)
	{
		EnsureDefaultBrush();
	}
#endif
}

void ARRFGIRegionVolume::PostRegisterAllComponents()
{
	Super::PostRegisterAllComponents();
#if WITH_EDITOR
	EnsureDefaultBrush();
#endif
	RegisterWithSubsystem();
}

void ARRFGIRegionVolume::BeginPlay()
{
	Super::BeginPlay();
	RegisterWithSubsystem();
}

void ARRFGIRegionVolume::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	UnregisterFromSubsystem();
	Super::EndPlay(EndPlayReason);
}

void ARRFGIRegionVolume::Destroyed()
{
	UnregisterFromSubsystem();
	Super::Destroyed();
}

#if WITH_EDITOR
void ARRFGIRegionVolume::EnsureDefaultBrush()
{
	if (GetBrushComponent() && GetBrushComponent()->Brush)
	{
		return;
	}
	if (Brush && Brush->Polys && Brush->Polys->Element.Num() > 0)
	{
		return;
	}

	UWorld* World = GetWorld();
	if (!World || World->bIsTearingDown || World->WorldType != EWorldType::Editor)
	{
		return;
	}
	if (!GetBrushComponent() || HasAnyFlags(RF_NeedPostLoad | RF_NeedPostLoadSubobjects | RF_BeginDestroyed))
	{
		return;
	}

	const EObjectFlags VolumeObjectFlags = GetFlags() & (RF_Transient | RF_Transactional);
	Brush = NewObject<UModel>(this, NAME_None, VolumeObjectFlags);
	Brush->Initialize(nullptr, true);
	Brush->Polys = NewObject<UPolys>(Brush, NAME_None, VolumeObjectFlags);
	GetBrushComponent()->Brush = Brush;

	UCubeBuilder* Builder = NewObject<UCubeBuilder>();
	BrushBuilder = DuplicateObject<UBrushBuilder>(Builder, this);
	Builder->Build(World, this);
	if (Brush && Brush->Polys && Brush->Polys->Element.Num() > 0 && GetBrushComponent()->Brush == Brush)
	{
		FBSPOps::csgPrepMovingBrush(this);
	}
}

void ARRFGIRegionVolume::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	MarkPackageDirty();
}
#endif

ARRFGIDetailVolume::ARRFGIDetailVolume()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	PrimaryActorTick.bTickEvenWhenPaused = true;
	PrimaryActorTick.bAllowTickOnDedicatedServer = false;
	RRFGIInitRegionBrush(this, FColor(40, 180, 255));

	ResponseField = CreateDefaultSubobject<URRFGIVolumeComponent>(TEXT("ResponseField"));
	BakeSettings.Resolution = 96;
}

bool ARRFGIDetailVolume::ShouldTickIfViewportsOnly() const
{
	return ResponseField && (ResponseField->HasPendingPreview() || ResponseField->HasPendingGpuUpload() || !ResponseField->HasGpuData());
}

void ARRFGIDetailVolume::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (ResponseField)
	{
		ResponseField->PollPendingGpuUpload();
		if (!ResponseField->HasGpuData())
		{
			ResponseField->RestoreGpuFromSaved();
		}
	}
	RefreshStatus();
#if WITH_EDITOR
	if (GIsEditor && ResponseField)
	{
		ResponseField->PollPreviewReadback(PreviewSettings);
	}
#endif
}

void ARRFGIDetailVolume::PostDuplicate(EDuplicateMode::Type DuplicateMode)
{
	Super::PostDuplicate(DuplicateMode);
	if (ResponseField && DuplicateMode != EDuplicateMode::PIE)
	{
		ResponseField->ResetBakeForEditorDuplicate();
	}
}

void ARRFGIDetailVolume::RefreshStatus()
{
	if (ResponseField)
	{
		const int32 Actual = ResponseField->GetResolution().X;
		if (Actual > 0 && (ResponseField->HasGpuData() || ResponseField->HasSavedBake()))
		{
			BakeSettings.BakedGrid = RRFGIBakedGridLabel(BakeSettings.Resolution, Actual);
		}
	}
	if (ResponseField && ResponseField->HasSavedBake())
	{
		const float Mb = ResponseField->GetSavedBlobBytes() / (1024.0f * 1024.0f);
		Status = FString::Printf(TEXT("Stored %.2f MB — save the level to keep it"), Mb);
		BakeSettings.SavedFileSize = FString::Printf(TEXT("%.2f MB"), Mb);
	}
	else if (ResponseField && ResponseField->HasGpuData())
	{
		Status = TEXT("Captured — click Store GI so it survives save / reopen");
		BakeSettings.SavedFileSize = TEXT("Not stored");
	}
	else
	{
		Status = TEXT("Not captured — click Capture Fallback Field (or recapture the parent volume)");
		BakeSettings.SavedFileSize = TEXT("Not stored");
	}
}

void ARRFGIDetailVolume::CaptureFallbackField()
{
	if (!ResponseField)
	{
		return;
	}

	const FBox Box = GetRegionBounds();
	if (!Box.IsValid || Box.GetExtent().GetAbsMin() < 1.0f)
	{
		UE_LOG(LogRRFGIRegion, Warning, TEXT("RRF-GI: skip detail capture on %s, bounds are invalid."), *GetName());
		return;
	}

	FRRFGIBakeSettings Settings = BakeSettings;
	if (!bOverrideQuality)
	{
		if (const ARRFGIVolume* Parent = RRFGIFindOverlappingParent(GetWorld(), Box))
		{
			Settings.Quality = Parent->BakeSettings.Quality;
			Settings.MonteCarloSamples = Parent->BakeSettings.MonteCarloSamples;
			Settings.OcclusionRayLength = Parent->BakeSettings.OcclusionRayLength;
			Settings.AOContrast = Parent->BakeSettings.AOContrast;
			Settings.bBakeLightShadows = Parent->BakeSettings.bBakeLightShadows;
			Settings.bSurfaceVoxelsOnly = Parent->BakeSettings.bSurfaceVoxelsOnly;
			Settings.SurfaceShellCm = Parent->BakeSettings.SurfaceShellCm;
			Settings.AOFalloff = Parent->BakeSettings.AOFalloff;
			Settings.bIncludeSky = Parent->BakeSettings.bIncludeSky;
			Settings.bIncludeEmissive = Parent->BakeSettings.bIncludeEmissive;
			Settings.BakeSource = Parent->BakeSettings.BakeSource;
			Settings.Resolution = FMath::Max(Settings.Resolution, Parent->BakeSettings.Resolution);
		}
	}

	RRFGIPrepareDetailBake(Settings, Box);

	ResponseField->SetIntensityScale(IntensityScale);
	Modify();
	ResponseField->Modify();
	ResponseField->CaptureFallbackField(Box, Settings, PreviewSettings, true);
	BakeSettings.BakedGrid = RRFGIBakedGridLabel(Settings.Resolution, ResponseField->GetResolution().X);
	RefreshStatus();
	UE_LOG(LogRRFGIRegion, Display, TEXT("RRF-GI captured detail field on %s."), *GetName());
}

void ARRFGIDetailVolume::StoreGI()
{
	if (!ResponseField)
	{
		return;
	}
	if (!ResponseField->HasGpuData() && !ResponseField->HasSavedBake())
	{
		UE_LOG(LogRRFGIRegion, Warning, TEXT("RRF-GI: capture the detail volume first, then Store GI on %s."), *GetName());
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 1, 6.0f, FColor::Orange,
				TEXT("RRF-GI detail: Capture first, then click Store GI."));
		}
		return;
	}

	Modify();
	ResponseField->Modify();
	if (!ResponseField->StoreCapturedGI(PreviewSettings))
	{
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 1, 6.0f, FColor::Red,
				TEXT("RRF-GI detail: Store GI failed. Wait a second after capture, then Store GI. VRAM warnings will also fail this."));
		}
		RefreshStatus();
		return;
	}
	MarkPackageDirty();
	RefreshStatus();
	if (GEngine)
	{
		GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 1, 8.0f, FColor::Cyan,
			*FString::Printf(TEXT("RRF-GI detail stored. Save the level. %s"), *Status));
	}
}

void ARRFGIDetailVolume::CaptureFromParent(const ARRFGIVolume& Parent)
{
	if (!bEnabled || !ResponseField)
	{
		return;
	}

	const FBox Box = GetRegionBounds();
	if (!Box.IsValid || !Box.Intersect(Parent.GetBounds().GetBox()))
	{
		return;
	}

	FRRFGIBakeSettings Settings = Parent.BakeSettings;
	Settings.Resolution = FMath::Max(BakeSettings.Resolution, Parent.BakeSettings.Resolution);
	if (bOverrideQuality)
	{
		Settings.Quality = BakeSettings.Quality;
		Settings.MonteCarloSamples = BakeSettings.MonteCarloSamples;
	}

	RRFGIPrepareDetailBake(Settings, Box);

	ResponseField->SetIntensityScale(IntensityScale);
	Modify();
	ResponseField->Modify();
	ResponseField->CaptureFallbackField(Box, Settings, PreviewSettings, true);
	BakeSettings.BakedGrid = RRFGIBakedGridLabel(Settings.Resolution, ResponseField->GetResolution().X);
	RefreshStatus();
}

ARRFGIBlockVolume::ARRFGIBlockVolume()
{
	RRFGIInitRegionBrush(this, FColor(220, 50, 50));
}

ARRFGIBeaconVolume::ARRFGIBeaconVolume()
{
	RRFGIInitRegionBrush(this, FColor(255, 200, 40));
}

float ARRFGIBeaconVolume::GetFalloffExtraCm() const
{
	if (AttenuationExtra >= 0.0f)
	{
		return AttenuationExtra;
	}
	return FMath::Max(static_cast<float>(GetRegionBounds().GetExtent().GetMax()), 1.0f);
}

void RRFGICollectBlockRegions(const UWorld* World, const FBox& Query, TArray<FRRFGIBlockRegion>& OutRegions, int32 MaxCount)
{
	OutRegions.Reset();
	if (!World || MaxCount <= 0)
	{
		return;
	}

	auto Consider = [&](const ARRFGIBlockVolume* Block)
	{
		if (!Block || !Block->bEnabled)
		{
			return;
		}
		const FBox Box = Block->GetRegionBounds();
		if (!Box.IsValid || (Query.IsValid && !Box.Intersect(Query)))
		{
			return;
		}
		FRRFGIBlockRegion Region;
		Region.Bounds = Box;
		Region.FadeCm = FMath::Clamp(Block->FadeCm, 1.0f, 400.0f);
		Region.Amount = FMath::Clamp(Block->Amount, 0.0f, 1.0f);
		Region.bCutBake = Block->bCutBake;
		OutRegions.Add(Region);
	};

	if (URRFGISubsystem* Subsystem = URRFGISubsystem::Get(World))
	{
		for (const TWeakObjectPtr<ARRFGIBlockVolume>& Weak : Subsystem->GetBlockVolumes())
		{
			Consider(Weak.Get());
			if (OutRegions.Num() >= MaxCount)
			{
				return;
			}
		}
		return;
	}

	for (TObjectIterator<ARRFGIBlockVolume> It; It; ++It)
	{
		if ((*It)->GetWorld() != World)
		{
			continue;
		}
		Consider(*It);
		if (OutRegions.Num() >= MaxCount)
		{
			return;
		}
	}
}

void RRFGICollectBlockBoxes(const UWorld* World, const FBox& Query, TArray<FBox>& OutBoxes, int32 MaxCount)
{
	OutBoxes.Reset();
	TArray<FRRFGIBlockRegion> Regions;
	RRFGICollectBlockRegions(World, Query, Regions, MaxCount);
	for (const FRRFGIBlockRegion& Region : Regions)
	{
		if (Region.bCutBake)
		{
			OutBoxes.Add(Region.Bounds);
		}
	}
}

void RRFGICollectOverlappingDetails(const UWorld* World, const FBox& Query, TArray<ARRFGIDetailVolume*>& OutDetails)
{
	OutDetails.Reset();
	if (!World)
	{
		return;
	}

	auto Consider = [&](ARRFGIDetailVolume* Detail)
	{
		if (!Detail || !Detail->bEnabled)
		{
			return;
		}
		const FBox Box = Detail->GetRegionBounds();
		if (!Box.IsValid || (Query.IsValid && !Box.Intersect(Query)))
		{
			return;
		}
		OutDetails.Add(Detail);
	};

	if (URRFGISubsystem* Subsystem = URRFGISubsystem::Get(World))
	{
		for (const TWeakObjectPtr<ARRFGIDetailVolume>& Weak : Subsystem->GetDetailVolumes())
		{
			Consider(Weak.Get());
		}
		return;
	}

	for (TObjectIterator<ARRFGIDetailVolume> It; It; ++It)
	{
		if ((*It)->GetWorld() == World)
		{
			Consider(*It);
		}
	}
}

ARRFGIVolume* RRFGIFindOverlappingParent(const UWorld* World, const FBox& Query)
{
	if (!World)
	{
		return nullptr;
	}

	ARRFGIVolume* Best = nullptr;
	float BestVolume = -1.0f;
	auto Consider = [&](ARRFGIVolume* Volume)
	{
		if (!Volume || !Volume->bEnabled)
		{
			return;
		}
		const FBox Box = Volume->GetBounds().GetBox();
		if (!Box.IsValid || (Query.IsValid && !Box.Intersect(Query)))
		{
			return;
		}
		const float Size = Box.GetVolume();
		if (Size >= BestVolume)
		{
			BestVolume = Size;
			Best = Volume;
		}
	};

	if (URRFGISubsystem* Subsystem = URRFGISubsystem::Get(World))
	{
		for (const TWeakObjectPtr<ARRFGIVolume>& Weak : Subsystem->GetVolumes())
		{
			Consider(Weak.Get());
		}
		return Best;
	}

	for (TObjectIterator<ARRFGIVolume> It; It; ++It)
	{
		if ((*It)->GetWorld() == World)
		{
			Consider(*It);
		}
	}
	return Best;
}
