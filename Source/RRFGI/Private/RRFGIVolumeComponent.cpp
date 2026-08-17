// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIVolumeComponent.h"
#include "RRFGIVolume.h"
#include "RRFGISceneLights.h"
#include "RRFGIGpuBake.h"
#include "RRFGISettings.h"
#include "RHICommandList.h"
#include "RenderingThread.h"
#include "RenderTargetPool.h"
#include "RHIStaticStates.h"
#include "TextureResource.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "UObject/UObjectIterator.h"
#include "Components/SkyLightComponent.h"
#include "CollisionQueryParams.h"
#include "Engine/EngineTypes.h"
#include "Async/ParallelFor.h"
#include "Misc/ScopedSlowTask.h"
#include "Templates/Atomic.h"
#include "Math/Float16.h"
#include "UObject/UObjectThreadContext.h"
#include "UObject/UObjectGlobals.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "RHIGlobals.h"
#include "HAL/PlatformProcess.h"
#include "Engine/Texture2D.h"
#include "GameFramework/Volume.h"

DEFINE_LOG_CATEGORY_STATIC(LogRRFGIBake, Log, All);

namespace RRFGIBake
{
	int32 SampleCountForQuality(const FRRFGIBakeSettings& Settings)
	{
		if (Settings.MonteCarloSamples >= 8)
		{
			return FMath::Clamp(Settings.MonteCarloSamples, 8, 64);
		}

		switch (Settings.Quality)
		{
		case ERRFGIBakeQuality::Fast: return 8;
		case ERRFGIBakeQuality::Quality: return 32;
		case ERRFGIBakeQuality::Ultra: return 48;
		default: return 16;
		}
	}

	FVector3f FibonacciSphere(int32 Index, int32 Count)
	{
		const float Phi = 3.14159265359f * (3.0f - FMath::Sqrt(5.0f));
		const float Y = 1.0f - ((static_cast<float>(Index) + 0.5f) / static_cast<float>(FMath::Max(Count, 1))) * 2.0f;
		const float Radius = FMath::Sqrt(FMath::Max(0.0f, 1.0f - Y * Y));
		const float Theta = Phi * static_cast<float>(Index);
		return FVector3f(FMath::Cos(Theta) * Radius, Y, FMath::Sin(Theta) * Radius);
	}

	float Hash01(int32 Index, int32 Salt)
	{
		uint32 Hash = static_cast<uint32>(Index) * 747796405u + static_cast<uint32>(Salt) * 2891336453u;
		Hash = (Hash ^ (Hash >> 16)) * 0x7feb352du;
		Hash = (Hash ^ (Hash >> 15)) * 0x846ca68bu;
		return static_cast<float>(Hash & 0xFFFFu) / 65535.0f;
	}

	bool TraceHit(UWorld* World, const FVector& Start, const FVector& End, const FCollisionQueryParams& Params, FHitResult& OutHit)
	{
		if (World->LineTraceSingleByChannel(OutHit, Start, End, ECC_WorldStatic, Params))
		{
			return true;
		}
		return World->LineTraceSingleByChannel(OutHit, Start, End, ECC_Visibility, Params);
	}

	bool TraceBlocked(UWorld* World, const FVector& Start, const FVector& End, const FCollisionQueryParams& Params)
	{
		return World->LineTraceTestByChannel(Start, End, ECC_WorldStatic, Params)
			|| World->LineTraceTestByChannel(Start, End, ECC_Visibility, Params);
	}
}

URRFGIVolumeComponent::URRFGIVolumeComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

namespace
{
	bool RRFGICanBlockOnRenderThread()
	{
		if (!GIsRHIInitialized || !FApp::CanEverRender() || IsRunningCommandlet())
		{
			return false;
		}
		if (IsAsyncLoading())
		{
			return false;
		}
		if (FUObjectThreadContext::Get().IsRoutingPostLoad)
		{
			return false;
		}
		return true;
	}
}

void URRFGIVolumeComponent::OnRegister()
{
	Super::OnRegister();
}

void URRFGIVolumeComponent::PostLoad()
{
	Super::PostLoad();
	if (HasSavedBake())
	{
		int32 Dim = 0;
		int32 Count = 0;
		int32 HeaderBytes = 0;
		FBox Bounds;
		if (RRFGIParseBakeBlob(SavedBakeBlob, Dim, Count, HeaderBytes, Bounds))
		{
			SavedResolution = FIntVector(Dim, Dim, Dim);
			Resolution = SavedResolution;
			if (Bounds.IsValid)
			{
				ApplyCapturedBounds(Bounds);
			}
			LoadStoredLookFromBlob();
			ApplySettingsToOwner();
		}
		else
		{
			Resolution = SavedResolution;
		}
	}
}

void URRFGIVolumeComponent::BeginPlay()
{
	Super::BeginPlay();
}

void URRFGIVolumeComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	Super::EndPlay(EndPlayReason);
}

void URRFGIVolumeComponent::BeginDestroy()
{
	ReleaseGpuData();
	Super::BeginDestroy();
}

bool URRFGIVolumeComponent::HasSavedBake() const
{
	if (SavedBakeBlob.Num() > 12)
	{
		return true;
	}
	const FString Path = GetExternalBakePath();
	return !Path.IsEmpty() && IFileManager::Get().FileSize(*Path) > 12;
}

FBox URRFGIVolumeComponent::GetWorldBounds() const
{
	if (CapturedWorldBounds.IsValid && CapturedWorldBounds.GetSize().GetMax() >= 1.0f)
	{
		return CapturedWorldBounds;
	}
	if (const AVolume* VolumeOwner = Cast<AVolume>(GetOwner()))
	{
		const FBox Box = VolumeOwner->GetBounds().GetBox();
		if (Box.IsValid)
		{
			return Box;
		}
	}
	if (const AActor* Owner = GetOwner())
	{
		return Owner->GetComponentsBoundingBox(true);
	}
	return FBox(ForceInit);
}

void URRFGIVolumeComponent::ApplyCapturedBounds(const FBox& WorldBounds)
{
	CapturedWorldBounds = WorldBounds;
	const FVector Extent = WorldBounds.GetExtent();
	WorldToVolumeScale = FVector4f(
		1.0f / FMath::Max(static_cast<float>(Extent.X * 2.0), 1.0f),
		1.0f / FMath::Max(static_cast<float>(Extent.Y * 2.0), 1.0f),
		1.0f / FMath::Max(static_cast<float>(Extent.Z * 2.0), 1.0f),
		1.0f);
	WorldToVolumeBias = FVector4f(
		static_cast<float>(-WorldBounds.Min.X),
		static_cast<float>(-WorldBounds.Min.Y),
		static_cast<float>(-WorldBounds.Min.Z),
		0.0f);
}

void URRFGIVolumeComponent::ReleaseGpuData()
{
	bHasGpuData = false;
	IrradianceVolumeRHI.SafeRelease();
	VisibilityVolumeRHI.SafeRelease();
	PreviewIrrReadback.Reset();
	PreviewVisReadback.Reset();
	PendingPreviewCopy.Reset();
}

namespace
{
	float DecodeF16(uint16 Encoded)
	{
		FFloat16 Value;
		Value.Encoded = Encoded;
		return float(Value);
	}

	uint16 EncodeF16(float Value)
	{
		return FFloat16(Value).Encoded;
	}

	FLinearColor DecodeIrradiance(const FRRFGISavedVoxel& Voxel)
	{
		return FLinearColor(DecodeF16(Voxel.IrrR), DecodeF16(Voxel.IrrG), DecodeF16(Voxel.IrrB), DecodeF16(Voxel.IrrA));
	}

	FLinearColor DecodeVisibility(const FRRFGISavedVoxel& Voxel)
	{
		return FLinearColor(DecodeF16(Voxel.VisR), DecodeF16(Voxel.VisG), DecodeF16(Voxel.VisB), DecodeF16(Voxel.VisA));
	}

	float 	PreviewHash(uint32 Index)
	{
		uint32 Hash = Index * 747796405u + 2891336453u;
		Hash = (Hash ^ (Hash >> 16)) * 0x7feb352du;
		Hash = (Hash ^ (Hash >> 15)) * 0x846ca68bu;
		return static_cast<float>(Hash & 0xFFFFu) / 65535.0f;
	}
}

void URRFGIVolumeComponent::MarkOwnerDirty() const
{
	if (AActor* Owner = GetOwner())
	{
		Owner->MarkPackageDirty();
	}
}

FString URRFGIVolumeComponent::GetExternalBakePath() const
{
	if (!StoredBakeRelativePath.IsEmpty())
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / StoredBakeRelativePath);
	}
	const AActor* Owner = GetOwner();
	if (!Owner)
	{
		return FString();
	}
	return FPaths::ConvertRelativePathToFull(
		FPaths::ProjectContentDir() / TEXT("RRFGI") / (Owner->GetActorGuid().ToString(EGuidFormats::Digits) + TEXT(".rrfgi")));
}

bool URRFGIVolumeComponent::WriteExternalBakeFile()
{
	if (SavedBakeBlob.Num() <= 12)
	{
		return false;
	}
	if (StoredBakeRelativePath.IsEmpty())
	{
		const AActor* Owner = GetOwner();
		const FString Id = Owner ? Owner->GetActorGuid().ToString(EGuidFormats::Digits) : TEXT("volume");
		StoredBakeRelativePath = FString::Printf(TEXT("Content/RRFGI/%s.rrfgi"), *Id);
	}
	const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / StoredBakeRelativePath);
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);

	TUniquePtr<FArchive> Ar(IFileManager::Get().CreateFileWriter(*Path, FILEWRITE_EvenIfReadOnly));
	if (!Ar.IsValid())
	{
		UE_LOG(LogRRFGIBake, Error, TEXT("RRF-GI could not create bake file %s"), *Path);
		return false;
	}
	Ar->Serialize(SavedBakeBlob.GetData(), SavedBakeBlob.Num());
	const bool bOk = !Ar->IsError();
	Ar.Reset();
	const int64 Written = IFileManager::Get().FileSize(*Path);
	if (!bOk || Written != SavedBakeBlob.Num())
	{
		UE_LOG(LogRRFGIBake, Error, TEXT("RRF-GI bake file write failed (%lld bytes, expected %d): %s"),
			Written, SavedBakeBlob.Num(), *Path);
		return false;
	}
	UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI wrote bake file %s (%.2f MB)."), *Path, Written / (1024.0f * 1024.0f));
	return true;
}

bool URRFGIVolumeComponent::ReadExternalBakeFile()
{
	const FString Path = GetExternalBakePath();
	if (Path.IsEmpty() || IFileManager::Get().FileSize(*Path) <= 12)
	{
		return false;
	}
	TArray<uint8> FileBlob;
	if (!FFileHelper::LoadFileToArray(FileBlob, *Path) || FileBlob.Num() <= 12)
	{
		return false;
	}
	int32 Dim = 0;
	int32 Count = 0;
	int32 HeaderBytes = 0;
	FBox Bounds;
	if (!RRFGIParseBakeBlob(FileBlob, Dim, Count, HeaderBytes, Bounds))
	{
		UE_LOG(LogRRFGIBake, Warning, TEXT("RRF-GI bake file is invalid: %s"), *Path);
		return false;
	}
	SavedBakeBlob = MoveTemp(FileBlob);
	SavedResolution = FIntVector(Dim, Dim, Dim);
	if (Bounds.IsValid)
	{
		ApplyCapturedBounds(Bounds);
	}
	UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI loaded bake file %s (%d voxels, %d^3)."), *Path, Count, Dim);
	LoadStoredLookFromBlob();
	ApplySettingsToOwner();
	return true;
}

bool URRFGIVolumeComponent::LoadExternalBakeIfNeeded()
{
	if (SavedBakeBlob.Num() > 12)
	{
		return true;
	}
	return ReadExternalBakeFile();
}

void URRFGIVolumeComponent::Serialize(FArchive& Ar)
{
	Super::Serialize(Ar);
	if (Ar.IsSaving() && Ar.IsPersistent() && !Ar.IsTransacting() && SavedBakeBlob.Num() > 12)
	{
		WriteExternalBakeFile();
	}
}

void URRFGIVolumeComponent::CompactSavedVoxels(
	const TArray<FFloat16Color>& Irradiance,
	const TArray<FFloat16Color>& Visibility,
	int32 Dim)
{
	SavedVoxels.Reset();
	SavedBakeBlob.Reset();
	SavedResolution = FIntVector(Dim, Dim, Dim);
	const int32 Count = Dim * Dim * Dim;
	if (Irradiance.Num() != Count || Visibility.Num() != Count)
	{
		return;
	}

	SavedVoxels.Reserve(Count / 8);
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const FLinearColor Irr = FLinearColor(Irradiance[Index]);
		if (Irr.A < 0.5f)
		{
			continue;
		}
		const FLinearColor Vis = FLinearColor(Visibility[Index]);
		FRRFGISavedVoxel Voxel;
		Voxel.Index = static_cast<uint32>(Index);
		Voxel.IrrR = EncodeF16(Irr.R);
		Voxel.IrrG = EncodeF16(Irr.G);
		Voxel.IrrB = EncodeF16(Irr.B);
		Voxel.IrrA = EncodeF16(Irr.A);
		Voxel.VisR = EncodeF16(Vis.R);
		Voxel.VisG = EncodeF16(Vis.G);
		Voxel.VisB = EncodeF16(Vis.B);
		Voxel.VisA = EncodeF16(Vis.A);
		SavedVoxels.Add(Voxel);
	}
	CaptureSettingsFromOwner();
	PackSavedBakeBlob();
	WriteExternalBakeFile();
}

void URRFGIVolumeComponent::ScatterSavedVoxels(
	TArray<FFloat16Color>& OutIrradiance,
	TArray<FFloat16Color>& OutVisibility) const
{
	const int32 Dim = SavedResolution.X;
	const int32 Count = Dim * Dim * Dim;
	OutIrradiance.SetNumZeroed(Count);
	OutVisibility.SetNumZeroed(Count);
	for (const FRRFGISavedVoxel& Voxel : SavedVoxels)
	{
		if (Voxel.Index >= static_cast<uint32>(Count))
		{
			continue;
		}
		OutIrradiance[Voxel.Index] = FFloat16Color(DecodeIrradiance(Voxel));
		OutVisibility[Voxel.Index] = FFloat16Color(DecodeVisibility(Voxel));
	}
}

int32 URRFGIVolumeComponent::GetSavedVoxelCount() const
{
	int32 Dim = 0;
	int32 Count = 0;
	int32 HeaderBytes = 0;
	FBox Bounds;
	if (RRFGIParseBakeBlob(SavedBakeBlob, Dim, Count, HeaderBytes, Bounds))
	{
		return Count;
	}
	return SavedVoxels.Num();
}

void URRFGIVolumeComponent::PackSavedBakeBlob()
{
	const uint32 Dim = static_cast<uint32>(FMath::Max(SavedResolution.X, 0));
	const uint32 Count = static_cast<uint32>(SavedVoxels.Num());
	SavedBakeBlob.SetNumUninitialized(RRFGIBakeHeaderV3Bytes + static_cast<int32>(Count) * RRFGIBakeVoxelBytes);
	uint8* Blob = SavedBakeBlob.GetData();
	RRFGIWriteBakeHeader(Blob, static_cast<int32>(Dim), static_cast<int32>(Count), CapturedWorldBounds,
		bHasStoredLook ? &StoredLook : nullptr);
	uint8* Record = Blob + RRFGIBakeHeaderV3Bytes;
	for (const FRRFGISavedVoxel& Voxel : SavedVoxels)
	{
		FMemory::Memcpy(Record, &Voxel.Index, sizeof(uint32));
		const uint16 Fields[8] = { Voxel.IrrR, Voxel.IrrG, Voxel.IrrB, Voxel.IrrA, Voxel.VisR, Voxel.VisG, Voxel.VisB, Voxel.VisA };
		FMemory::Memcpy(Record + 4, Fields, sizeof(Fields));
		Record += RRFGIBakeVoxelBytes;
	}
}

bool URRFGIVolumeComponent::UnpackSavedBakeBlob()
{
	int32 Dim = 0;
	int32 Count = 0;
	int32 HeaderBytes = 0;
	FBox Bounds;
	if (!RRFGIParseBakeBlob(SavedBakeBlob, Dim, Count, HeaderBytes, Bounds))
	{
		return SavedVoxels.Num() > 0;
	}

	SavedResolution = FIntVector(Dim, Dim, Dim);
	if (Bounds.IsValid)
	{
		ApplyCapturedBounds(Bounds);
	}
	LoadStoredLookFromBlob();
	SavedVoxels.SetNumUninitialized(Count);
	const uint8* Record = SavedBakeBlob.GetData() + HeaderBytes;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		FRRFGISavedVoxel& Voxel = SavedVoxels[Index];
		FMemory::Memcpy(&Voxel.Index, Record, sizeof(uint32));
		uint16 Fields[8];
		FMemory::Memcpy(Fields, Record + 4, sizeof(Fields));
		Voxel.IrrR = Fields[0];
		Voxel.IrrG = Fields[1];
		Voxel.IrrB = Fields[2];
		Voxel.IrrA = Fields[3];
		Voxel.VisR = Fields[4];
		Voxel.VisG = Fields[5];
		Voxel.VisB = Fields[6];
		Voxel.VisA = Fields[7];
		Record += RRFGIBakeVoxelBytes;
	}
	return true;
}

void URRFGIVolumeComponent::CaptureSettingsFromOwner()
{
	ARRFGIVolume* Volume = Cast<ARRFGIVolume>(GetOwner());
	if (!Volume)
	{
		return;
	}

	StoredLook.Bake = Volume->BakeSettings;
	StoredLook.Contact = Volume->Contact;
	StoredLook.Ambient = Volume->Ambient;
	StoredLook.Bounce = Volume->Bounce;
	StoredLook.Ambient.HDRI = nullptr;
	StoredLook.AmbientHDRI = Volume->Ambient.HDRI ? FSoftObjectPath(Volume->Ambient.HDRI.Get()) : FSoftObjectPath();
	StoredLook.IntensityScale = Volume->IntensityScale;
	StoredLook.FilterStrength = Volume->FilterStrength;
	StoredLook.bEnabled = Volume->bEnabled;
	StoredLook.bShowBakePreview = Volume->bShowBakePreview;
	StoredLook.PreviewMode = Volume->PreviewMode;
	StoredLook.PreviewPointSize = Volume->PreviewPointSize;
	StoredLook.Preview = Volume->PreviewSettings;
	bHasStoredLook = true;
}

void URRFGIVolumeComponent::LoadStoredLookFromBlob()
{
	FRRFGIStoredVolumeState FromBlob;
	if (RRFGIReadStoredState(SavedBakeBlob, FromBlob))
	{
		StoredLook = FromBlob;
		bHasStoredLook = true;
		bAppliedStoredLook = false;
	}
}

void URRFGIVolumeComponent::ApplySettingsToOwner()
{
	if (!bHasStoredLook || bAppliedStoredLook)
	{
		return;
	}

	ARRFGIVolume* Volume = Cast<ARRFGIVolume>(GetOwner());
	if (!Volume)
	{
		return;
	}

	const FString FileSize = Volume->BakeSettings.SavedFileSize;
	Volume->BakeSettings = StoredLook.Bake;
	Volume->BakeSettings.SavedFileSize = FileSize;
	Volume->Contact = StoredLook.Contact;
	Volume->Ambient = StoredLook.Ambient;
	Volume->Bounce = StoredLook.Bounce;
	if (StoredLook.AmbientHDRI.IsValid())
	{
		UObject* Loaded = StoredLook.AmbientHDRI.ResolveObject();
		if (!Loaded)
		{
			Loaded = StoredLook.AmbientHDRI.TryLoad();
		}
		Volume->Ambient.HDRI = Cast<UTexture2D>(Loaded);
	}
	Volume->IntensityScale = StoredLook.IntensityScale;
	Volume->FilterStrength = StoredLook.FilterStrength;
	Volume->bEnabled = StoredLook.bEnabled;
	Volume->bShowBakePreview = StoredLook.bShowBakePreview;
	Volume->PreviewMode = StoredLook.PreviewMode;
	Volume->PreviewPointSize = StoredLook.PreviewPointSize;
	Volume->PreviewSettings = StoredLook.Preview;
	SetIntensityScale(StoredLook.IntensityScale);
	bAppliedStoredLook = true;
	UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI restored volume settings from bake file on %s."), *GetNameSafe(Volume));
}

void URRFGIVolumeComponent::RestoreGpuFromSaved()
{
	if (HasAnyFlags(RF_ClassDefaultObject) || !RRFGICanBlockOnRenderThread())
	{
		return;
	}
	LoadExternalBakeIfNeeded();
	if (!bHasGpuData)
	{
		LoadStoredLookFromBlob();
		ApplySettingsToOwner();
	}
	if (!HasSavedBake() || bHasGpuData)
	{
		return;
	}

	int32 Dim = 0;
	int32 Count = 0;
	int32 HeaderBytes = 0;
	FBox BlobBounds;
	RRFGIParseBakeBlob(SavedBakeBlob, Dim, Count, HeaderBytes, BlobBounds);
	LoadStoredLookFromBlob();
	ApplySettingsToOwner();

	if (SavedVoxels.Num() == 0)
	{
		UnpackSavedBakeBlob();
	}

	FTextureRHIRef RestoredIrradiance;
	FTextureRHIRef RestoredVisibility;
	if (!RRFGIRestoreGpuBake(SavedBakeBlob, RestoredIrradiance, RestoredVisibility))
	{
		if (SavedVoxels.Num() == 0 && !UnpackSavedBakeBlob())
		{
			UE_LOG(LogRRFGIBake, Warning, TEXT("RRF-GI: saved bake is present but could not be restored."));
			return;
		}
		Resolution = SavedResolution;
		TArray<FFloat16Color> Irradiance;
		TArray<FFloat16Color> Visibility;
		ScatterSavedVoxels(Irradiance, Visibility);
		UploadVolume_RenderThread(Irradiance, Visibility, Resolution);
	}
	else
	{
		if (Dim >= 8)
		{
			SavedResolution = FIntVector(Dim, Dim, Dim);
		}
		Resolution = SavedResolution;
		IrradianceVolumeRHI = RestoredIrradiance;
		VisibilityVolumeRHI = RestoredVisibility;
	}

	if (BlobBounds.IsValid)
	{
		ApplyCapturedBounds(BlobBounds);
	}
	else if (CapturedWorldBounds.IsValid)
	{
		ApplyCapturedBounds(CapturedWorldBounds);
	}
	else if (const AVolume* VolumeOwner = Cast<AVolume>(GetOwner()))
	{
		ApplyCapturedBounds(VolumeOwner->GetBounds().GetBox());
	}

	bHasGpuData = IrradianceVolumeRHI.IsValid();
	if (!bHasGpuData)
	{
		return;
	}

	BakePreview.Reset();
	RRFGIEnqueuePreviewReadback(
		IrradianceVolumeRHI,
		VisibilityVolumeRHI,
		Resolution.X,
		PreviewIrrReadback,
		PreviewVisReadback,
		PreviewGridDim,
		PreviewReadbackCount);

	const ARRFGIVolume* Volume = Cast<ARRFGIVolume>(GetOwner());
	if (SavedVoxels.Num() > 0)
	{
		RebuildBakePreview(Volume ? Volume->PreviewSettings : FRRFGIPreviewSettings());
	}
	SavedVoxels.Empty();
	UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI restored saved bake %d^3 (%s)."),
		Resolution.X, *GetNameSafe(GetOwner()));
}

void URRFGIVolumeComponent::RebuildBakePreview(const FRRFGIPreviewSettings& Preview)
{
	if (PreviewGridDim > 1
		&& PreviewGridIrradiance.Num() == PreviewGridDim * PreviewGridDim * PreviewGridDim
		&& PreviewGridVisibility.Num() == PreviewGridIrradiance.Num())
	{
		BuildBakePreviewFromDense(PreviewGridIrradiance, PreviewGridVisibility, PreviewGridDim, Preview);
		return;
	}

	BakePreview.Reset();
	const int32 Dim = SavedResolution.X;
	if (Dim < 2 || SavedVoxels.Num() == 0)
	{
		return;
	}

	const int32 Count = Dim * Dim * Dim;
	TBitArray<> Valid;
	Valid.Init(false, Count);
	for (const FRRFGISavedVoxel& Voxel : SavedVoxels)
	{
		if (Voxel.Index < static_cast<uint32>(Count))
		{
			Valid[Voxel.Index] = true;
		}
	}

	auto NeighborValid = [&](int32 X, int32 Y, int32 Z) -> bool
	{
		if (X < 0 || Y < 0 || Z < 0 || X >= Dim || Y >= Dim || Z >= Dim)
		{
			return false;
		}
		return Valid[X + Y * Dim + Z * Dim * Dim];
	};

	const int32 MaxPoints = FMath::Clamp(Preview.MaxPoints, 1000, 80000);
	BakePreview.Reserve(FMath::Min(MaxPoints, SavedVoxels.Num()));
	for (const FRRFGISavedVoxel& Voxel : SavedVoxels)
	{
		if (BakePreview.Num() >= MaxPoints)
		{
			break;
		}
		const int32 Index = static_cast<int32>(Voxel.Index);
		const int32 X = Index % Dim;
		const int32 Y = (Index / Dim) % Dim;
		const int32 Z = Index / (Dim * Dim);
		int32 AxisHits = 0;
		if (NeighborValid(X - 1, Y, Z) || NeighborValid(X + 1, Y, Z))
		{
			++AxisHits;
		}
		if (NeighborValid(X, Y - 1, Z) || NeighborValid(X, Y + 1, Z))
		{
			++AxisHits;
		}
		if (NeighborValid(X, Y, Z - 1) || NeighborValid(X, Y, Z + 1))
		{
			++AxisHits;
		}

		ERRFGIPreviewClass Class = ERRFGIPreviewClass::Wall;
		float Density = Preview.WallDensity;
		if (AxisHits <= 1)
		{
			Class = ERRFGIPreviewClass::Corner;
			Density = Preview.CornerDensity;
		}
		else if (AxisHits == 2)
		{
			Class = ERRFGIPreviewClass::Edge;
			Density = Preview.EdgeDensity;
		}
		if (PreviewHash(Voxel.Index) > Density)
		{
			continue;
		}

		FRRFGIBakePreviewPoint Point;
		Point.LocalUVW = FVector(
			(static_cast<float>(X) + 0.5f) / Dim,
			(static_cast<float>(Y) + 0.5f) / Dim,
			(static_cast<float>(Z) + 0.5f) / Dim);
		Point.Irradiance = DecodeIrradiance(Voxel);
		Point.AmbientOcclusion = FMath::Clamp(DecodeVisibility(Voxel).A, 0.0f, 1.0f);
		Point.Class = Class;
		BakePreview.Add(Point);
	}
}

void URRFGIVolumeComponent::BuildBakePreviewFromDense(
	const TArray<FFloat16Color>& Irradiance,
	const TArray<FFloat16Color>& Visibility,
	int32 Dim,
	const FRRFGIPreviewSettings& Preview)
{
	BakePreview.Reset();
	const int32 Count = Dim * Dim * Dim;
	if (Dim < 2 || Irradiance.Num() != Count || Visibility.Num() != Count)
	{
		return;
	}

	auto IsValid = [&](int32 X, int32 Y, int32 Z) -> bool
	{
		if (X < 0 || Y < 0 || Z < 0 || X >= Dim || Y >= Dim || Z >= Dim)
		{
			return false;
		}
		return FLinearColor(Irradiance[X + Y * Dim + Z * Dim * Dim]).A >= 0.5f;
	};

	const int32 MaxPoints = FMath::Clamp(Preview.MaxPoints, 1000, 80000);
	const int32 Step = FMath::Max(Dim / 32, 1);
	BakePreview.Reserve(FMath::Min(MaxPoints, 32 * 32 * 32));
	for (int32 Z = 0; Z < Dim && BakePreview.Num() < MaxPoints; Z += Step)
	{
		for (int32 Y = 0; Y < Dim && BakePreview.Num() < MaxPoints; Y += Step)
		{
			for (int32 X = 0; X < Dim && BakePreview.Num() < MaxPoints; X += Step)
			{
				const int32 Index = X + Y * Dim + Z * Dim * Dim;
				const FLinearColor Irr = FLinearColor(Irradiance[Index]);
				const bool bValid = Irr.A >= 0.5f;
				ERRFGIPreviewClass Class = ERRFGIPreviewClass::Empty;
				float Density = Preview.EmptyDensity;
				if (bValid)
				{
					int32 AxisHits = 0;
					if (IsValid(X - 1, Y, Z) || IsValid(X + 1, Y, Z))
					{
						++AxisHits;
					}
					if (IsValid(X, Y - 1, Z) || IsValid(X, Y + 1, Z))
					{
						++AxisHits;
					}
					if (IsValid(X, Y, Z - 1) || IsValid(X, Y, Z + 1))
					{
						++AxisHits;
					}
					Class = ERRFGIPreviewClass::Wall;
					Density = FMath::Max(Preview.WallDensity, 0.35f);
					if (AxisHits <= 1)
					{
						Class = ERRFGIPreviewClass::Corner;
						Density = FMath::Max(Preview.CornerDensity, 0.85f);
					}
					else if (AxisHits == 2)
					{
						Class = ERRFGIPreviewClass::Edge;
						Density = FMath::Max(Preview.EdgeDensity, 0.55f);
					}
				}
				if (!bValid)
				{
					if (Density <= 0.0f || PreviewHash(static_cast<uint32>(Index)) > Density)
					{
						continue;
					}
				}

				FRRFGIBakePreviewPoint Point;
				Point.LocalUVW = FVector(
					(static_cast<float>(X) + 0.5f) / Dim,
					(static_cast<float>(Y) + 0.5f) / Dim,
					(static_cast<float>(Z) + 0.5f) / Dim);
				Point.Irradiance = Irr;
				Point.AmbientOcclusion = FMath::Clamp(FLinearColor(Visibility[Index]).A, 0.0f, 1.0f);
				Point.Class = Class;
				BakePreview.Add(Point);
			}
		}
	}
}

void URRFGIVolumeComponent::PollPreviewReadback(const FRRFGIPreviewSettings& Preview)
{
	if (PendingPreviewCopy.IsValid() && FPlatformAtomics::AtomicRead(&PendingPreviewCopy->bDone) != 0)
	{
		PreviewGridIrradiance = MoveTemp(PendingPreviewCopy->Irradiance);
		PreviewGridVisibility = MoveTemp(PendingPreviewCopy->Visibility);
		PreviewGridDim = PendingPreviewCopy->Dim;
		PendingPreviewCopy.Reset();
		BuildBakePreviewFromDense(PreviewGridIrradiance, PreviewGridVisibility, PreviewGridDim, Preview);
		UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI preview ready: %d points."), BakePreview.Num());
		return;
	}

	if (!PreviewIrrReadback.IsValid() || !PreviewVisReadback.IsValid() || PreviewReadbackCount <= 0)
	{
		return;
	}
	if (!PreviewIrrReadback->IsReady() || !PreviewVisReadback->IsReady())
	{
		return;
	}

	const int32 Count = PreviewReadbackCount;
	const int32 Dim = PreviewGridDim;
	const uint32 Bytes = static_cast<uint32>(Count * sizeof(FVector4f));
	TSharedPtr<FRHIGPUBufferReadback> IrrReadback = PreviewIrrReadback;
	TSharedPtr<FRHIGPUBufferReadback> VisReadback = PreviewVisReadback;
	PreviewIrrReadback.Reset();
	PreviewVisReadback.Reset();

	TSharedPtr<FPreviewCopy> Copy = MakeShared<FPreviewCopy>();
	Copy->Dim = Dim;
	PendingPreviewCopy = Copy;

	ENQUEUE_RENDER_COMMAND(RRFGILockPreview)(
		[Copy, IrrReadback, VisReadback, Count, Bytes](FRHICommandListImmediate&)
		{
			Copy->Irradiance.SetNumUninitialized(Count);
			Copy->Visibility.SetNumUninitialized(Count);
			if (const FVector4f* IrrPtr = static_cast<const FVector4f*>(IrrReadback->Lock(Bytes)))
			{
				for (int32 i = 0; i < Count; ++i)
				{
					Copy->Irradiance[i] = FFloat16Color(FLinearColor(IrrPtr[i].X, IrrPtr[i].Y, IrrPtr[i].Z, IrrPtr[i].W));
				}
			}
			IrrReadback->Unlock();
			if (const FVector4f* VisPtr = static_cast<const FVector4f*>(VisReadback->Lock(Bytes)))
			{
				for (int32 i = 0; i < Count; ++i)
				{
					Copy->Visibility[i] = FFloat16Color(FLinearColor(VisPtr[i].X, VisPtr[i].Y, VisPtr[i].Z, VisPtr[i].W));
				}
			}
			VisReadback->Unlock();
			FPlatformAtomics::InterlockedExchange(&Copy->bDone, 1);
		});
}

bool URRFGIVolumeComponent::StoreCapturedGI(const FRRFGIPreviewSettings& Preview)
{
	(void)Preview;
	if (!bHasGpuData || !IrradianceVolumeRHI.IsValid())
	{
		return HasSavedBake();
	}

	TArray<uint8> Blob;
	if (!RRFGIReadbackGpuBake(IrradianceVolumeRHI, VisibilityVolumeRHI, Resolution.X, GetWorldBounds(), Blob))
	{
		return HasSavedBake();
	}

	CaptureSettingsFromOwner();
	RRFGIEnsureV3Blob(Blob, GetWorldBounds(), StoredLook);
	SavedBakeBlob = MoveTemp(Blob);
	SavedResolution = Resolution;
	SavedVoxels.Empty();
	if (!CapturedWorldBounds.IsValid)
	{
		if (const AVolume* VolumeOwner = Cast<AVolume>(GetOwner()))
		{
			ApplyCapturedBounds(VolumeOwner->GetBounds().GetBox());
		}
	}
	MarkOwnerDirty();
	WriteExternalBakeFile();
	return SavedBakeBlob.Num() > 12;
}

void URRFGIVolumeComponent::CaptureFallbackField(const FBox& WorldBounds, const FRRFGIBakeSettings& Settings, const FRRFGIPreviewSettings& Preview)
{
	const int32 RequestedDim = RRFGIRequestedBakeDim(Settings.Resolution);
	const int32 Dim = RRFGIGpuVolumeDimForWorld(RequestedDim, WorldBounds.GetSize().GetMax());
	Resolution = FIntVector(Dim, Dim, Dim);
	if (RequestedDim != Dim && GEngine)
	{
		GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 3, 8.0f, FColor::Orange,
			FString::Printf(TEXT("RRF-GI: %d^3 → %d^3 (%.0f cm cells). Large volumes stay coarse so lighting interpolates, not occupancy cubes."),
				RequestedDim, Dim, WorldBounds.GetSize().GetMax() / FMath::Max(Dim, 1)));
	}

	UWorld* World = GetWorld();
	AActor* Owner = GetOwner();
	FLinearColor SkyColor = FLinearColor(0.02f, 0.022f, 0.03f);
	FRRFGIPackedLight PackedLights[16];
	int32 LightCount = 0;
	const URRFGISettings* PluginSettings = GetDefault<URRFGISettings>();
	const int32 MaxLights = PluginSettings ? FMath::Clamp(PluginSettings->MaxDynamicLights, 1, 16) : 16;
	const bool bReplaceLumen = PluginSettings ? PluginSettings->bReplaceLumen : true;
	const float BounceScale = bReplaceLumen ? 0.9f : 0.12f;
	const int32 SampleCount = RRFGIBake::SampleCountForQuality(Settings);
	const float RayLength = FMath::Clamp(Settings.OcclusionRayLength, 40.0f, 4000.0f);
	const float AOContrast = FMath::Clamp(Settings.AOContrast, 0.5f, 3.0f);
	const float AOFalloff = FMath::Clamp(Settings.AOFalloff, 0.25f, 4.0f);

	if (World)
	{
		if (Settings.bIncludeSky && (!PluginSettings || PluginSettings->bUseSkyLight))
		{
			for (TObjectIterator<USkyLightComponent> It; It; ++It)
			{
				if (*It && (*It)->GetWorld() == World && (*It)->IsVisible())
				{
					SkyColor = (*It)->GetLightColor() * FMath::Max((*It)->Intensity, 0.0f) * 0.18f;
					break;
				}
			}
		}

		LightCount = RRFGIGatherSceneLights(World, PackedLights, MaxLights, BounceScale);
		UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI bake: %d^3, %d rays, %d lights, device %s."),
			Dim, SampleCount, LightCount, Settings.BakeDevice == ERRFGIBakeDevice::GPU ? TEXT("GPU") : TEXT("CPU"));
	}

	if (Settings.BakeDevice == ERRFGIBakeDevice::GPU && World)
	{
		const double StartTime = FPlatformTime::Seconds();
		FTextureRHIRef GpuIrradiance;
		FTextureRHIRef GpuVisibility;
		const ARRFGIVolume* OwnerVolume = Cast<ARRFGIVolume>(Owner);
		const FVector3f BounceStrength = OwnerVolume
			? FVector3f(OwnerVolume->Bounce.First, OwnerVolume->Bounce.Second, OwnerVolume->Bounce.Third)
			: FVector3f(0.45f, 0.32f, 0.18f);
		const bool bGpuOk = RRFGIRunGpuBake(
			World,
			GetOwner(),
			WorldBounds,
			Settings,
			PackedLights,
			LightCount,
			SkyColor,
			GpuIrradiance,
			GpuVisibility,
			BounceStrength);
		const double ElapsedMs = (FPlatformTime::Seconds() - StartTime) * 1000.0;
		if (bGpuOk && GpuIrradiance.IsValid())
		{
			UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI GPU bake finished in %.0f ms."), ElapsedMs);
			if (GEngine)
			{
				GEngine->AddOnScreenDebugMessage(0x52464749, 8.0f, FColor::Cyan,
					FString::Printf(TEXT("RRF-GI GPU bake %.0f ms (%d^3). Switch Bake Device to CPU to compare."), ElapsedMs, Dim));
			}
			ApplyCapturedBounds(WorldBounds);
			IrradianceVolumeRHI = GpuIrradiance;
			VisibilityVolumeRHI = GpuVisibility;
			BakePreview.Reset();
			RRFGIEnqueuePreviewReadback(
				IrradianceVolumeRHI,
				VisibilityVolumeRHI,
				Dim,
				PreviewIrrReadback,
				PreviewVisReadback,
				PreviewGridDim,
				PreviewReadbackCount);
			bHasGpuData = true;
			bBakedLightShadows = Settings.bBakeLightShadows;
			if (StoreCapturedGI(Preview))
			{
				UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI GPU bake ready and stored (%s). Save the level to keep it after reopen."),
					*GetNameSafe(GetOwner()));
			}
			else
			{
				UE_LOG(LogRRFGIBake, Warning, TEXT("RRF-GI GPU bake is live but Store GI readback failed. Click Store GI before closing."));
			}
			return;
		}
		UE_LOG(LogRRFGIBake, Warning, TEXT("RRF-GI GPU bake failed (%.0f ms). Not falling back to CPU (that freezes the editor)."), ElapsedMs);
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(0x52464749, 8.0f, FColor::Red,
				TEXT("RRF-GI GPU bake failed. Check Output Log. CPU fallback is disabled."));
		}
		if (Settings.BakeDevice == ERRFGIBakeDevice::GPU)
		{
			return;
		}
	}

	TArray<FFloat16Color> Irradiance;
	TArray<FFloat16Color> Visibility;
	Irradiance.SetNumZeroed(Dim * Dim * Dim);
	Visibility.SetNumZeroed(Dim * Dim * Dim);

	FCollisionQueryParams TraceParams(SCENE_QUERY_STAT(RRFGIBake), false, Owner);
	TraceParams.bReturnPhysicalMaterial = false;

	const FVector VolumeMin = WorldBounds.Min;
	const FVector VolumeSize = WorldBounds.Max - WorldBounds.Min;
	const float VoxelSize = FMath::Max3(VolumeSize.X, VolumeSize.Y, VolumeSize.Z) / static_cast<float>(Dim);
	const bool bMonteCarlo = Settings.bMonteCarlo && World != nullptr;
	const bool bSoftShadows = Settings.bSoftAreaShadows;
	const bool bSurfaceOnly = Settings.bSurfaceVoxelsOnly;
	const float ShellRadius = FMath::Max(Settings.SurfaceShellCm, VoxelSize * 1.25f);
	TAtomic<int32> BakedCount{0};
	TAtomic<int32> EmptyCount{0};
	TAtomic<int32> SolidCount{0};

	auto WriteInvalid = [&](int32 Index)
	{
		const FLinearColor Invalid(0.0f, 0.0f, 0.0f, 0.0f);
		Irradiance[Index] = FFloat16Color(Invalid);
		Visibility[Index] = FFloat16Color(Invalid);
	};

	auto BakeCell = [&](int32 X, int32 Y, int32 Z)
	{
		const int32 Index = X + Y * Dim + Z * Dim * Dim;
		const FVector Local(
			(static_cast<float>(X) + 0.5f) / Dim,
			(static_cast<float>(Y) + 0.5f) / Dim,
			(static_cast<float>(Z) + 0.5f) / Dim);
		FVector WorldPos = VolumeMin + Local * VolumeSize;
		FVector3f WorldPos3(WorldPos);

		if (!bMonteCarlo)
		{
			FLinearColor Cell = SkyColor * 0.25f;
			Cell.A = 1.0f;
			FVector3f DominantDir = FVector3f::UpVector;
			float DominantWeight = 0.0f;
			for (int32 LightIndex = 0; LightIndex < LightCount; ++LightIndex)
			{
				FVector3f L;
				const float Atten = RRFGIPackedLightAttenuation(PackedLights[LightIndex], WorldPos3, L);
				if (Atten <= 1e-5f)
				{
					continue;
				}
				const FLinearColor Bounce(
					PackedLights[LightIndex].ColorSpot.X,
					PackedLights[LightIndex].ColorSpot.Y,
					PackedLights[LightIndex].ColorSpot.Z);
				Cell += Bounce * (Atten * 0.5f);
				if (Atten > DominantWeight)
				{
					DominantWeight = Atten;
					DominantDir = L;
				}
			}
			Cell.A = 1.0f;
			Irradiance[Index] = FFloat16Color(Cell);
			Visibility[Index] = FFloat16Color(FLinearColor(
				DominantDir.X * 0.5f + 0.5f,
				DominantDir.Y * 0.5f + 0.5f,
				DominantDir.Z * 0.5f + 0.5f,
				1.0f));
			return;
		}

		static const FVector Cardinal[6] = {
			FVector(1, 0, 0), FVector(-1, 0, 0),
			FVector(0, 1, 0), FVector(0, -1, 0),
			FVector(0, 0, 1), FVector(0, 0, -1)
		};

		int32 SolidHits = 0;
		int32 ShellHits = 0;
		float MinCardinalDist = ShellRadius;
		FVector InwardNormal = FVector::ZeroVector;
		for (int32 C = 0; C < 6; ++C)
		{
			FHitResult Hit;
			if (RRFGIBake::TraceHit(World, WorldPos, WorldPos + Cardinal[C] * ShellRadius, TraceParams, Hit))
			{
				if (Hit.Distance <= FMath::Max(VoxelSize * 2.0f, 16.0f))
				{
					++ShellHits;
				}
				if (Hit.Distance < VoxelSize * 0.65f)
				{
					++SolidHits;
				}
				if (Hit.Distance < MinCardinalDist)
				{
					MinCardinalDist = Hit.Distance;
					InwardNormal += Hit.ImpactNormal;
				}
			}
		}

		if (SolidHits >= 4)
		{
			WriteInvalid(Index);
			SolidCount++;
			return;
		}

		if (bSurfaceOnly && ShellHits == 0)
		{
			WriteInvalid(Index);
			EmptyCount++;
			return;
		}

		if (!InwardNormal.IsNearlyZero())
		{
			WorldPos += InwardNormal.GetSafeNormal() * 4.0f;
			WorldPos3 = FVector3f(WorldPos);
		}

		float OcclusionSum = 0.0f;
		FLinearColor IrradianceSum = FLinearColor::Black;
		FVector3f DominantDir = FVector3f::UpVector;
		float DominantWeight = 0.0f;

		for (int32 S = 0; S < SampleCount; ++S)
		{
			const FVector3f Dir = RRFGIBake::FibonacciSphere(S, SampleCount);
			const FVector RayDir(Dir);
			const FVector Start = WorldPos + RayDir * 1.5f;
			const FVector End = WorldPos + RayDir * RayLength;
			FHitResult Hit;
			if (RRFGIBake::TraceHit(World, Start, End, TraceParams, Hit))
			{
				const float T = FMath::Clamp(Hit.Distance / RayLength, 0.0f, 1.0f);
				OcclusionSum += 1.0f - T;
				const float Ndot = FMath::Clamp(FVector::DotProduct(-RayDir, Hit.ImpactNormal), 0.0f, 1.0f);
				IrradianceSum += SkyColor * (0.12f * Ndot * T);
			}
			else if (Settings.bIncludeSky && RayDir.Z > 0.45f)
			{
				IrradianceSum += SkyColor;
			}
		}

		const float InvSamples = 1.0f / static_cast<float>(SampleCount);
		float AO = 1.0f - (OcclusionSum * InvSamples);
		const float FalloffCm = FMath::Max(4.0f, ShellRadius / AOFalloff);
		const float Proximity = FMath::Clamp(MinCardinalDist / FalloffCm, 0.0f, 1.0f);
		AO *= FMath::Lerp(0.55f, 1.0f, Proximity);
		AO = FMath::Pow(FMath::Clamp(AO, 0.0f, 1.0f), AOContrast);
		IrradianceSum *= InvSamples;

		for (int32 LightIndex = 0; LightIndex < LightCount; ++LightIndex)
		{
			FVector3f L;
			const float Atten = RRFGIPackedLightAttenuation(PackedLights[LightIndex], WorldPos3, L);
			if (Atten <= 1e-5f)
			{
				continue;
			}

			const FRRFGIPackedLight& Light = PackedLights[LightIndex];
			const float Type = Light.DirType.W;
			float VisibilityToLight = 0.0f;
			int32 ShadowRays = 1;
			if (Settings.bBakeLightShadows)
			{
				ShadowRays = (bSoftShadows) ? 4 : 2;
			}
			else if (bSoftShadows && Type > 1.5f && Light.ColorSpot.W > 4.0f)
			{
				ShadowRays = 4;
			}

			for (int32 RayIndex = 0; RayIndex < ShadowRays; ++RayIndex)
			{
				FVector LightPos;
				if (Type < 1.5f)
				{
					LightPos = WorldPos + FVector(L) * 50000.0f;
				}
				else
				{
					LightPos = FVector(Light.PosRadius.X, Light.PosRadius.Y, Light.PosRadius.Z);
					if (ShadowRays > 1)
					{
						FVector Tangent, Bitangent;
						FVector(-L).FindBestAxisVectors(Tangent, Bitangent);
						const float Radius = FMath::Max(Light.ColorSpot.W, 8.0f);
						const float Jx = (RRFGIBake::Hash01(Index, LightIndex * 8 + RayIndex) - 0.5f) * 2.0f * Radius;
						const float Jy = (RRFGIBake::Hash01(Index, LightIndex * 8 + RayIndex + 17) - 0.5f) * 2.0f * Radius;
						LightPos += Tangent * Jx + Bitangent * Jy;
					}
				}

				const FVector ToLight = LightPos - WorldPos;
				const float Dist = ToLight.Size();
				if (Dist < 2.0f)
				{
					VisibilityToLight += 1.0f;
					continue;
				}

				const FVector Start = WorldPos + ToLight.GetSafeNormal() * 2.0f;
				const FVector End = WorldPos + ToLight * ((Dist - 2.0f) / Dist);
				if (!RRFGIBake::TraceBlocked(World, Start, End, TraceParams))
				{
					VisibilityToLight += 1.0f;
				}
			}

			VisibilityToLight /= static_cast<float>(ShadowRays);
			if (VisibilityToLight <= 1e-4f)
			{
				continue;
			}

			const FLinearColor Bounce(Light.ColorSpot.X, Light.ColorSpot.Y, Light.ColorSpot.Z);
			IrradianceSum += Bounce * (Atten * VisibilityToLight);
			if (Atten * VisibilityToLight > DominantWeight)
			{
				DominantWeight = Atten * VisibilityToLight;
				DominantDir = L;
			}
		}

		IrradianceSum.R = FMath::Clamp(IrradianceSum.R, 0.0f, 16.0f);
		IrradianceSum.G = FMath::Clamp(IrradianceSum.G, 0.0f, 16.0f);
		IrradianceSum.B = FMath::Clamp(IrradianceSum.B, 0.0f, 16.0f);
		IrradianceSum.A = 1.0f;

		Irradiance[Index] = FFloat16Color(IrradianceSum);
		Visibility[Index] = FFloat16Color(FLinearColor(
			DominantDir.X * 0.5f + 0.5f,
			DominantDir.Y * 0.5f + 0.5f,
			DominantDir.Z * 0.5f + 0.5f,
			AO));
		BakedCount++;
	};

	if (bMonteCarlo)
	{
		FScopedSlowTask SlowTask(Dim, NSLOCTEXT("RRFGI", "MonteCarloBake", "RRF-GI surface-voxel bake"));
		SlowTask.MakeDialog(true);
		for (int32 Z = 0; Z < Dim; ++Z)
		{
			if (SlowTask.ShouldCancel())
			{
				UE_LOG(LogRRFGIBake, Warning, TEXT("RRF-GI bake cancelled at slice %d/%d."), Z, Dim);
				break;
			}
			SlowTask.EnterProgressFrame(1);
			ParallelFor(Dim, [&](int32 Y)
			{
				for (int32 X = 0; X < Dim; ++X)
				{
					BakeCell(X, Y, Z);
				}
			});
		}
	}
	else
	{
		for (int32 Z = 0; Z < Dim; ++Z)
		{
			for (int32 Y = 0; Y < Dim; ++Y)
			{
				for (int32 X = 0; X < Dim; ++X)
				{
					BakeCell(X, Y, Z);
				}
			}
		}
	}

	ApplyCapturedBounds(WorldBounds);

	if (bMonteCarlo)
	{
		BlurVolumeField(Irradiance, Visibility, Dim);
	}

	CompactSavedVoxels(Irradiance, Visibility, Dim);
	RebuildBakePreview(Preview);
	SavedVoxels.Empty();
	UploadVolume_RenderThread(Irradiance, Visibility, Resolution);
	bHasGpuData = IrradianceVolumeRHI.IsValid();
	bBakedLightShadows = Settings.bBakeLightShadows;
	MarkOwnerDirty();

	UE_LOG(LogRRFGIBake, Display,
		TEXT("RRF-GI bake done: %d surface voxels, %d empty skipped, %d solid skipped (grid %d^3)."),
		BakedCount.Load(), EmptyCount.Load(), SolidCount.Load(), Dim);
}

void URRFGIVolumeComponent::BlurVolumeField(TArray<FFloat16Color>& Irradiance, TArray<FFloat16Color>& Visibility, int32 Dim)
{
	const int32 Count = Dim * Dim * Dim;
	if (Irradiance.Num() != Count || Visibility.Num() != Count)
	{
		return;
	}

	auto IndexOf = [Dim](int32 X, int32 Y, int32 Z)
	{
		return FMath::Clamp(X, 0, Dim - 1) + FMath::Clamp(Y, 0, Dim - 1) * Dim + FMath::Clamp(Z, 0, Dim - 1) * Dim * Dim;
	};

	TArray<FFloat16Color> IrradianceBlur = Irradiance;
	TArray<FFloat16Color> VisibilityBlur = Visibility;
	const float Kernel[3] = { 0.25f, 0.5f, 0.25f };
	const int32 Offsets[3] = { -1, 0, 1 };

	auto BlurAxis = [&](int32 Axis)
	{
		for (int32 Z = 0; Z < Dim; ++Z)
		{
			for (int32 Y = 0; Y < Dim; ++Y)
			{
				for (int32 X = 0; X < Dim; ++X)
				{
					const int32 Center = IndexOf(X, Y, Z);
					const float CenterValid = FLinearColor(Irradiance[Center]).A;
					if (CenterValid < 0.5f)
					{
						IrradianceBlur[Center] = Irradiance[Center];
						VisibilityBlur[Center] = Visibility[Center];
						continue;
					}

					FLinearColor Irr = FLinearColor(0, 0, 0, 0);
					FLinearColor Vis = FLinearColor(0, 0, 0, 0);
					float WeightSum = 0.0f;
					for (int32 K = 0; K < 3; ++K)
					{
						const int32 Offset = Offsets[K];
						const int32 SX = Axis == 0 ? X + Offset : X;
						const int32 SY = Axis == 1 ? Y + Offset : Y;
						const int32 SZ = Axis == 2 ? Z + Offset : Z;
						const int32 SampleIndex = IndexOf(SX, SY, SZ);
						const FLinearColor SampleIrr(Irradiance[SampleIndex]);
						if (SampleIrr.A < 0.5f)
						{
							continue;
						}
						const float W = Kernel[K];
						Irr += SampleIrr * W;
						Vis += FLinearColor(Visibility[SampleIndex]) * W;
						WeightSum += W;
					}
					if (WeightSum > 1e-4f)
					{
						FLinearColor OutIrr = Irr / WeightSum;
						OutIrr.A = 1.0f;
						IrradianceBlur[Center] = FFloat16Color(OutIrr);
						VisibilityBlur[Center] = FFloat16Color(Vis / WeightSum);
					}
				}
			}
		}
		Irradiance = IrradianceBlur;
		Visibility = VisibilityBlur;
	};

	BlurAxis(0);
	BlurAxis(1);
	BlurAxis(2);
}

void URRFGIVolumeComponent::UploadVolume_RenderThread(
	const TArray<FFloat16Color>& Irradiance,
	const TArray<FFloat16Color>& Visibility,
	FIntVector Dims)
{
	if (Dims.X < 8 || Irradiance.Num() != Dims.X * Dims.Y * Dims.Z)
	{
		return;
	}

	struct FResult
	{
		FTextureRHIRef IrradianceRHI;
		FTextureRHIRef VisibilityRHI;
	};
	TSharedRef<FResult> Result = MakeShared<FResult>();
	TArray<FFloat16Color> IrradianceCopy = Irradiance;
	TArray<FFloat16Color> VisibilityCopy = Visibility;
	FEvent* Done = FPlatformProcess::GetSynchEventFromPool(true);

	ENQUEUE_RENDER_COMMAND(RRFGIUploadVolume)(
		[Result, Done, IrradianceCopy, VisibilityCopy, Dims](FRHICommandListImmediate& RHICmdList)
		{
			FRHITextureCreateDesc IrradianceDesc = FRHITextureCreateDesc::Create3D(
				TEXT("RRFGI.IrradianceVolume"),
				Dims.X,
				Dims.Y,
				Dims.Z,
				PF_FloatRGBA);
			IrradianceDesc.AddFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::UAV);
			Result->IrradianceRHI = RHICreateTexture(IrradianceDesc);

			FRHITextureCreateDesc VisibilityDesc = FRHITextureCreateDesc::Create3D(
				TEXT("RRFGI.VisibilityVolume"),
				Dims.X,
				Dims.Y,
				Dims.Z,
				PF_FloatRGBA);
			VisibilityDesc.AddFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::UAV);
			Result->VisibilityRHI = RHICreateTexture(VisibilityDesc);

			FUpdateTextureRegion3D Region(0, 0, 0, 0, 0, 0, Dims.X, Dims.Y, Dims.Z);
			const uint32 RowPitch = Dims.X * sizeof(FFloat16Color);
			const uint32 SlicePitch = RowPitch * Dims.Y;
			RHIUpdateTexture3D(Result->IrradianceRHI, 0, Region, RowPitch, SlicePitch, reinterpret_cast<const uint8*>(IrradianceCopy.GetData()));
			RHIUpdateTexture3D(Result->VisibilityRHI, 0, Region, RowPitch, SlicePitch, reinterpret_cast<const uint8*>(VisibilityCopy.GetData()));
			Done->Trigger();
		});

	Done->Wait();
	FPlatformProcess::ReturnSynchEventToPool(Done);
	IrradianceVolumeRHI = Result->IrradianceRHI;
	VisibilityVolumeRHI = Result->VisibilityRHI;
}
