#include "RRFGIVolume.h"
#include "RRFGIVolumeComponent.h"
#include "RRFGISubsystem.h"
#include "Components/BrushComponent.h"
#include "Engine/CollisionProfile.h"

ARRFGIVolume::ARRFGIVolume()
{
	PrimaryActorTick.bCanEverTick = false;

	GetBrushComponent()->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
	GetBrushComponent()->bAlwaysCreatePhysicsState = false;
	GetBrushComponent()->SetGenerateOverlapEvents(false);

	ResponseField = CreateDefaultSubobject<URRFGIVolumeComponent>(TEXT("ResponseField"));

#if WITH_EDITORONLY_DATA
	bIsSpatiallyLoaded = false;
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
	if (ResponseField)
	{
		ResponseField->SetIntensityScale(IntensityScale);
		ResponseField->CaptureFallbackField(GetBounds().GetBox(), BakeSettings);
	}
}
