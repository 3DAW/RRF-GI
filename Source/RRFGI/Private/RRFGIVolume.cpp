#include "RRFGIVolume.h"
#include "RRFGIVolumeComponent.h"
#include "RRFGISubsystem.h"
#include "Components/BrushComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/Engine.h"
#include "Engine/Polys.h"
#include "Model.h"
#include "DrawDebugHelpers.h"

#if WITH_EDITOR
#include "Builders/CubeBuilder.h"
#include "BSPOps.h"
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
	return bShowBakePreview;
}

void ARRFGIVolume::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
#if WITH_EDITOR
	if (bShowBakePreview && GIsEditor)
	{
		if (const UWorld* World = GetWorld())
		{
			if (!World->IsGameWorld())
			{
				DrawBakePreview();
			}
		}
	}
#endif
}

void ARRFGIVolume::PostActorCreated()
{
	Super::PostActorCreated();
#if WITH_EDITOR
	EnsureDefaultBrush();
#endif
}

void ARRFGIVolume::PostLoad()
{
	Super::PostLoad();
#if WITH_EDITOR
	if (GIsEditor)
	{
		EnsureDefaultBrush();
	}
#endif
}

void ARRFGIVolume::PostRegisterAllComponents()
{
	Super::PostRegisterAllComponents();

	if (URRFGISubsystem* Subsystem = URRFGISubsystem::Get(GetWorld()))
	{
		Subsystem->RegisterVolume(this);
	}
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
		if (!ResponseField->HasGpuData())
		{
			CaptureFallbackField();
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
		return;
	}

	ResponseField->SetIntensityScale(IntensityScale);
	ResponseField->CaptureFallbackField(Box, BakeSettings);

	const FIntVector Dims = ResponseField->GetResolution();
	UE_LOG(LogRRFGI, Display, TEXT("RRF-GI captured fallback field %dx%dx%d on %s"), Dims.X, Dims.Y, Dims.Z, *GetName());
	if (GEngine)
	{
		GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this), 8.0f, FColor::Green,
			FString::Printf(TEXT("RRF-GI captured %dx%dx%d.  r.RRFGI.Visualize 1=GI 2=AO 3=heat 4=corners 5=raw.  Set Intensity Scale back to 1."), Dims.X, Dims.Y, Dims.Z));
	}
}

#if WITH_EDITOR
void ARRFGIVolume::EnsureDefaultBrush()
{
	if (Brush && Brush->Polys)
	{
		return;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	const EObjectFlags VolumeObjectFlags = GetFlags() & (RF_Transient | RF_Transactional);
	Brush = NewObject<UModel>(this, NAME_None, VolumeObjectFlags);
	Brush->Initialize(nullptr, true);
	Brush->Polys = NewObject<UPolys>(Brush, NAME_None, VolumeObjectFlags);
	if (UBrushComponent* BrushComp = GetBrushComponent())
	{
		BrushComp->Brush = Brush;
	}

	UCubeBuilder* Builder = NewObject<UCubeBuilder>();
	BrushBuilder = DuplicateObject<UBrushBuilder>(Builder, this);
	Builder->Build(World, this);
	FBSPOps::csgPrepMovingBrush(this);
}

void ARRFGIVolume::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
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

	const float Size = PreviewPointSize;
	for (const FRRFGIBakePreviewPoint& Point : Points)
	{
		FLinearColor Color;
		switch (PreviewMode)
		{
		case ERRFGIPreviewMode::AmbientOcclusion:
			Color = FLinearColor(Point.AmbientOcclusion, Point.AmbientOcclusion, Point.AmbientOcclusion);
			break;
		case ERRFGIPreviewMode::Corners:
		{
			const float Crease = FMath::Pow(1.0f - Point.AmbientOcclusion, 1.6f);
			Color = FLinearColor(Crease, Crease * 0.25f, 0.04f);
			break;
		}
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

		DrawDebugPoint(GetWorld(), Point.Position, Size, Color.ToFColor(true), false, 0.0f, SDPG_World);
	}
}
#endif
