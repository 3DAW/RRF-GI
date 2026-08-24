// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIVolume.h"
#include "RRFGIVolumeComponent.h"
#include "RRFGIRegionVolume.h"
#include "RRFGISubsystem.h"
#include "Components/BrushComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/Polys.h"
#include "Model.h"
#include "DrawDebugHelpers.h"
#include "Misc/ScopedSlowTask.h"

#if WITH_EDITOR
#include "Builders/CubeBuilder.h"
#include "BSPOps.h"
#include "FileHelpers.h"
#include "Modules/ModuleManager.h"
#include "PropertyEditorModule.h"
#include "Framework/Notifications/NotificationManager.h"
#include "Widgets/Notifications/SNotificationList.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogRRFGI, Log, All);

namespace
{
	FLinearColor RRFGIHeatmap(float T)
	{
		T = FMath::Clamp(T, 0.0f, 1.0f);
		if (T < 0.25f)
		{
			return FLinearColor::LerpUsingHSV(FLinearColor(0.02f, 0.05f, 0.35f), FLinearColor(0.05f, 0.55f, 0.85f), T / 0.25f);
		}
		if (T < 0.5f)
		{
			return FLinearColor::LerpUsingHSV(FLinearColor(0.05f, 0.55f, 0.85f), FLinearColor(0.15f, 0.85f, 0.25f), (T - 0.25f) / 0.25f);
		}
		if (T < 0.75f)
		{
			return FLinearColor::LerpUsingHSV(FLinearColor(0.15f, 0.85f, 0.25f), FLinearColor(0.95f, 0.85f, 0.1f), (T - 0.5f) / 0.25f);
		}
		return FLinearColor::LerpUsingHSV(FLinearColor(0.95f, 0.85f, 0.1f), FLinearColor(0.95f, 0.12f, 0.05f), (T - 0.75f) / 0.25f);
	}
}

ARRFGIVolume::ARRFGIVolume()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	PrimaryActorTick.bTickEvenWhenPaused = true;
	PrimaryActorTick.bAllowTickOnDedicatedServer = false;

	GetBrushComponent()->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
	GetBrushComponent()->bAlwaysCreatePhysicsState = false;
	GetBrushComponent()->SetGenerateOverlapEvents(false);

	ResponseField = CreateDefaultSubobject<URRFGIVolumeComponent>(TEXT("ResponseField"));

#if WITH_EDITORONLY_DATA
	bIsSpatiallyLoaded = false;
#endif
}

bool ARRFGIVolume::ShouldTickIfViewportsOnly() const
{
	return bShowBakePreview
		|| (ResponseField && (ResponseField->HasPendingPreview() || ResponseField->HasPendingGpuUpload() || !ResponseField->HasGpuData()));
}

void ARRFGIVolume::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
#if WITH_EDITOR
	if (GIsEditor)
	{
		if (ResponseField)
		{
			ResponseField->PollPendingGpuUpload();
			ResponseField->PollPreviewReadback(PreviewSettings);
			if (!ResponseField->HasGpuData())
			{
				ResponseField->RestoreGpuFromSaved();
			}
		}
		if (bShowBakePreview)
		{
			if (const UWorld* World = GetWorld())
			{
				if (!World->IsGameWorld())
				{
					DrawBakePreview();
				}
			}
		}
	}
#endif
}

void ARRFGIVolume::PostActorCreated()
{
	Super::PostActorCreated();
	if (ResponseField)
	{
		ResponseField->EnsureBakeId();
	}
}

void ARRFGIVolume::PostDuplicate(EDuplicateMode::Type DuplicateMode)
{
	Super::PostDuplicate(DuplicateMode);
	if (DuplicateMode == EDuplicateMode::PIE)
	{
		return;
	}
	if (ResponseField)
	{
		ResponseField->ResetBakeForEditorDuplicate();
	}
	SavedGIFileSize = TEXT("Not stored");
	BakeSettings.SavedFileSize = SavedGIFileSize;
}

#if WITH_EDITOR
void ARRFGIVolume::PostEditImport()
{
	Super::PostEditImport();
	if (ResponseField)
	{
		ResponseField->ResetBakeForEditorDuplicate();
	}
	SavedGIFileSize = TEXT("Not stored");
	BakeSettings.SavedFileSize = SavedGIFileSize;
}
#endif

void ARRFGIVolume::PostLoad()
{
	Super::PostLoad();
#if WITH_EDITOR
	if (GIsEditor)
	{
		EnsureDefaultBrush();
		if (FMath::IsNearlyEqual(PreviewPointSize, 10.0f))
		{
			PreviewPointSize = 1.0f;
		}
		RefreshSavedGIFileSize(false);
	}
#endif
}

void ARRFGIVolume::PostRegisterAllComponents()
{
	Super::PostRegisterAllComponents();

#if WITH_EDITOR
	// After T3D paste/duplicate the imported brush is already on the actor. Building a
	// cube here used to run during PostActorCreated and crash inside csgPrepMovingBrush.
	EnsureDefaultBrush();
#endif

	if (URRFGISubsystem* Subsystem = URRFGISubsystem::Get(GetWorld()))
	{
		Subsystem->RegisterVolume(this);
	}
#if WITH_EDITOR
	if (GIsEditor)
	{
		RefreshSavedGIFileSize(false);
	}
#endif
}

void ARRFGIVolume::BeginPlay()
{
	Super::BeginPlay();

	if (URRFGISubsystem* Subsystem = URRFGISubsystem::Get(GetWorld()))
	{
		Subsystem->RegisterVolume(this);
	}

	if (ResponseField)
	{
		ResponseField->SetIntensityScale(IntensityScale);
		ResponseField->RequestGpuRestore();
		if (!ResponseField->HasGpuData())
		{
			ResponseField->RestoreGpuFromSaved();
		}
	}
}

void ARRFGIVolume::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (URRFGISubsystem* Subsystem = URRFGISubsystem::Get(GetWorld()))
	{
		Subsystem->UnregisterVolume(this);
	}

	Super::EndPlay(EndPlayReason);
}

void ARRFGIVolume::Destroyed()
{
	if (URRFGISubsystem* Subsystem = URRFGISubsystem::Get(GetWorld()))
	{
		Subsystem->UnregisterVolume(this);
	}

	Super::Destroyed();
}

void ARRFGIVolume::CaptureFallbackField()
{
	if (!ResponseField)
	{
		return;
	}

	const FBox Box = GetBounds().GetBox();
	if (!Box.IsValid || Box.GetExtent().GetAbsMin() < 1.0f)
	{
		UE_LOG(LogRRFGI, Warning, TEXT("RRF-GI: skip capture on %s, volume bounds are invalid."), *GetName());
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this), 8.0f, FColor::Red,
				TEXT("RRF-GI: this volume has invalid bounds. Scale the box, then capture again."));
		}
		return;
	}

	ResponseField->SetIntensityScale(IntensityScale);
	Modify();
	if (ResponseField)
	{
		ResponseField->Modify();
	}
	ResponseField->CaptureFallbackField(Box, BakeSettings, PreviewSettings);
	BakeSettings.BakedGrid = RRFGIBakedGridLabel(BakeSettings.Resolution, ResponseField->GetResolution().X);
#if WITH_EDITOR
	RefreshSavedGIFileSize(true);
#endif
	if (ResponseField->HasGpuData() && bRefreshRealtimeLightsAfterBake)
	{
		ResponseField->RequestRealtimeLightRefresh();
	}

	TArray<ARRFGIDetailVolume*> Details;
	RRFGICollectOverlappingDetails(GetWorld(), Box, Details);
	for (ARRFGIDetailVolume* Detail : Details)
	{
		if (Detail)
		{
			Detail->CaptureFromParent(*this);
		}
	}

	const bool bOk = ResponseField->HasGpuData() || ResponseField->HasSavedBake();
	const FIntVector Dims = ResponseField->GetResolution();
	if (bOk)
	{
		UE_LOG(LogRRFGI, Display, TEXT("RRF-GI captured fallback field %dx%dx%d on %s"), Dims.X, Dims.Y, Dims.Z, *GetName());
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this), 8.0f, FColor::Green,
				FString::Printf(TEXT("RRF-GI captured %dx%dx%d on %s. Store GI, then save the level."), Dims.X, Dims.Y, Dims.Z, *GetName()));
		}
	}
	else
	{
		UE_LOG(LogRRFGI, Warning, TEXT("RRF-GI capture produced no bake on %s."), *GetName());
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this), 8.0f, FColor::Red,
				FString::Printf(TEXT("RRF-GI capture failed on %s. Check Output Log."), *GetName()));
		}
	}
}

void ARRFGIVolume::RefreshRealtimeLights()
{
	if (!ResponseField)
	{
		return;
	}

	ResponseField->RequestRealtimeLightRefresh();
	if (GEngine)
	{
		GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 2, 4.0f, FColor::Green,
			TEXT("RRF-GI: realtime lights will refresh on the next frame."));
	}
}

void ARRFGIVolume::StoreGI()
{
	if (!ResponseField)
	{
		return;
	}

	if (!ResponseField->HasGpuData() && !ResponseField->HasSavedBake())
	{
		UE_LOG(LogRRFGI, Warning, TEXT("RRF-GI: capture first, then Store GI on %s."), *GetName());
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 1, 6.0f, FColor::Orange,
				TEXT("RRF-GI: Capture first, then click Store GI."));
		}
		return;
	}

	Modify();
	ResponseField->Modify();

	FScopedSlowTask Slow(2.0f, NSLOCTEXT("RRFGI", "StoreGI", "Storing RRF-GI..."));
	Slow.MakeDialog(true);
	Slow.EnterProgressFrame(1.0f, NSLOCTEXT("RRFGI", "StoreGIReadback", "Copying surface voxels from GPU..."));
	if (!ResponseField->StoreCapturedGI(PreviewSettings))
	{
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 1, 6.0f, FColor::Red,
				TEXT("RRF-GI: Store GI failed. Capture again, then Store GI."));
		}
		return;
	}
	MarkPackageDirty();

#if WITH_EDITOR
	RefreshSavedGIFileSize(true);
	Slow.EnterProgressFrame(1.0f, NSLOCTEXT("RRFGI", "StoreGISave", "Saving compact GI with the level..."));
	TArray<UPackage*> PackagesToSave;
	PackagesToSave.Add(GetOutermost());
	const bool bSaved = UEditorLoadingAndSavingUtils::SavePackages(PackagesToSave, false);
	const FString Message = bSaved
		? FString::Printf(TEXT("RRF-GI saved %s."), *SavedGIFileSize)
		: TEXT("RRF-GI: Store GI failed to save the level.");
	UE_LOG(LogRRFGI, Display, TEXT("%s"), *Message);
	if (GEngine)
	{
		GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 1, 8.0f, bSaved ? FColor::Cyan : FColor::Red, Message);
	}
	if (bSaved)
	{
		FNotificationInfo Info(FText::FromString(Message));
		Info.ExpireDuration = 6.0f;
		Info.bFireAndForget = true;
		FSlateNotificationManager::Get().AddNotification(Info);
	}
#endif
}

#if WITH_EDITOR
void ARRFGIVolume::RefreshSavedGIFileSize(bool bRefreshDetails)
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
		SavedGIFileSize = FString::Printf(TEXT("%.2f MB"), Mb);
		BakeSettings.SavedFileSize = SavedGIFileSize;
	}
	else
	{
		SavedGIFileSize = TEXT("Not stored");
		BakeSettings.SavedFileSize = SavedGIFileSize;
	}

	if (bRefreshDetails && GIsEditor && FModuleManager::Get().IsModuleLoaded(TEXT("PropertyEditor")))
	{
		FPropertyEditorModule& PropertyEditor = FModuleManager::GetModuleChecked<FPropertyEditorModule>(TEXT("PropertyEditor"));
		PropertyEditor.NotifyCustomizationModuleChanged();
	}
}

void ARRFGIVolume::EnsureDefaultBrush()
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

void ARRFGIVolume::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	MarkPackageDirty();
	const FProperty* Member = PropertyChangedEvent.MemberProperty;
	if (ResponseField && Member && Member->GetFName() == GET_MEMBER_NAME_CHECKED(ARRFGIVolume, PreviewSettings))
	{
		ResponseField->RebuildBakePreview(PreviewSettings);
	}
}

void ARRFGIVolume::DrawBakePreview() const
{
	if (!ResponseField || !GetWorld())
	{
		return;
	}

	const TArray<FRRFGIBakePreviewPoint>& Points = ResponseField->GetBakePreview();
	if (Points.Num() == 0)
	{
		return;
	}

	const FBox Box = GetBounds().GetBox();
	const FVector Extent = Box.Max - Box.Min;
	for (const FRRFGIBakePreviewPoint& Point : Points)
	{
		FLinearColor Color;
		switch (PreviewMode)
		{
		case ERRFGIPreviewMode::AmbientOcclusion:
			Color = FLinearColor(Point.AmbientOcclusion, Point.AmbientOcclusion, Point.AmbientOcclusion);
			break;
		case ERRFGIPreviewMode::Corners:
			if (Point.Class == ERRFGIPreviewClass::Corner)
			{
				Color = FLinearColor(1.0f, 0.35f, 0.05f);
			}
			else if (Point.Class == ERRFGIPreviewClass::Edge)
			{
				Color = FLinearColor(0.95f, 0.8f, 0.12f);
			}
			else if (Point.Class == ERRFGIPreviewClass::Empty)
			{
				Color = FLinearColor(0.08f, 0.08f, 0.1f);
			}
			else
			{
				Color = FLinearColor(0.2f, 0.45f, 0.9f);
			}
			break;
		case ERRFGIPreviewMode::Heatmap:
			Color = RRFGIHeatmap(Point.Irradiance.GetLuminance() * 0.45f);
			break;
		default:
		{
			const float Lum = FMath::Max(Point.Irradiance.GetLuminance(), 1e-4f);
			Color = Point.Irradiance / (1.0f + Lum);
			break;
		}
		}

		const FVector WorldPos = Box.Min + Point.LocalUVW * Extent;
		DrawDebugPoint(GetWorld(), WorldPos, FMath::Max(PreviewPointSize, 0.5f), Color.ToFColor(true), false, 0.0f, SDPG_World);
	}
}
#endif
