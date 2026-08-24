// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIVolumeComponent.h"
#include "RRFGIVolume.h"
#include "RRFGIRegionVolume.h"
#include "RRFGISceneLights.h"
#include "RRFGIGpuBake.h"
#include "RRFGILumenSnapshot.h"
#include "RRFGISettings.h"
#include "RRFGIModule.h"
#include "RRFGIViewExtension.h"
#include "Modules/ModuleManager.h"
#include "RHICommandList.h"
#include "RenderingThread.h"
#include "RenderTargetPool.h"
#include "RHIStaticStates.h"
#include "TextureResource.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Engine/EngineTypes.h"
#include "UObject/Package.h"
#include "Misc/PackageName.h"
#include "Misc/Char.h"
#include "UObject/UObjectIterator.h"
#include "Components/SkyLightComponent.h"
#include "Misc/ScopedSlowTask.h"
#include "Math/Float16.h"
#include "UObject/UObjectThreadContext.h"
#include "UObject/UObjectGlobals.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "RHIGlobals.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformAtomics.h"
#include "Engine/Texture2D.h"
#include "GameFramework/Volume.h"
#include "Serialization/ArchiveProxy.h"
#include "Serialization/BulkData.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/LinkerLoad.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"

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
		case ERRFGIBakeQuality::Fast: return 16;
		case ERRFGIBakeQuality::Quality: return 32;
		case ERRFGIBakeQuality::Ultra: return 48;
		default: return 16;
		}
	}
}

URRFGIVolumeComponent::URRFGIVolumeComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.bTickEvenWhenPaused = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
	bTickInEditor = true;
	bAutoActivate = true;
}

namespace
{
	bool RRFGICanUploadGpu()
	{
		if (!GIsRHIInitialized || !FApp::CanEverRender() || IsRunningCommandlet())
		{
			return false;
		}
		if (!IsInGameThread() || IsInParallelGameThread())
		{
			return false;
		}
		if (FUObjectThreadContext::Get().IsRoutingPostLoad)
		{
			return false;
		}
		if (IsAsyncLoading())
		{
			return false;
		}
		return true;
	}

	void RRFGIRefreshOwnerFileSize(const URRFGIVolumeComponent* Comp)
	{
#if WITH_EDITOR
		if (!Comp)
		{
			return;
		}
		if (ARRFGIVolume* Volume = Cast<ARRFGIVolume>(Comp->GetOwner()))
		{
			Volume->RefreshSavedGIFileSize(true);
		}
		else if (ARRFGIDetailVolume* Detail = Cast<ARRFGIDetailVolume>(Comp->GetOwner()))
		{
			const float SizeMb = Comp->GetSavedBlobBytes() / (1024.0f * 1024.0f);
			Detail->BakeSettings.SavedFileSize = SizeMb > 0.0001f
				? FString::Printf(TEXT("%.2f MB"), SizeMb)
				: TEXT("Not stored");
		}
#endif
	}

	/** UE 5.8 asserts at MarkScriptSerializationEnd inside Super::Serialize. Seek leftover first. */
	class FRRFGISkipScriptSlackArchive final : public FArchiveProxy
	{
	public:
		UObject* Target = nullptr;
		int64 AbsoluteEnd = INDEX_NONE;
		bool* bSkipped = nullptr;

		explicit FRRFGISkipScriptSlackArchive(FArchive& Inner)
			: FArchiveProxy(Inner)
		{
		}

		virtual void MarkScriptSerializationEnd(const UObject* Obj) override
		{
			if (Obj == Target && AbsoluteEnd > 0)
			{
				const int64 Now = InnerArchive.Tell();
				if (Now < AbsoluteEnd)
				{
					UE_LOG(LogRRFGIBake, Display,
						TEXT("RRF-GI skipped %lld leftover script bytes on %s (old umap format)."),
						AbsoluteEnd - Now, *GetNameSafe(Target));
					InnerArchive.Seek(AbsoluteEnd);
					if (bSkipped)
					{
						*bSkipped = true;
					}
				}
			}
			InnerArchive.MarkScriptSerializationEnd(Obj);
		}
	};
}

void URRFGIVolumeComponent::OnRegister()
{
	Super::OnRegister();
	EnsureBakeId();
	RequestGpuRestore();
}

void URRFGIVolumeComponent::PostLoad()
{
	Super::PostLoad();
	EnsureBakeId();
	if (SavedBakeBlob.Num() > 12)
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
		else if (SavedResolution.X >= 8)
		{
			Resolution = SavedResolution;
		}
	}
}

void URRFGIVolumeComponent::BeginPlay()
{
	Super::BeginPlay();
	RequestGpuRestore();
	RestoreGpuFromSaved();
}

void URRFGIVolumeComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	PollPendingGpuUpload();
	if (!bHasGpuData)
	{
		RestoreGpuFromSaved();
	}
	StopRestoreTickIfIdle();
}

void URRFGIVolumeComponent::RequestGpuRestore()
{
	if (bHasGpuData || HasAnyFlags(RF_ClassDefaultObject))
	{
		return;
	}
	bLoggedMissingBake = false;
	SetComponentTickEnabled(true);
}

void URRFGIVolumeComponent::StopRestoreTickIfIdle()
{
	if (bHasGpuData && !PendingVolumeUpload.IsValid())
	{
		SetComponentTickEnabled(false);
	}
}

void URRFGIVolumeComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	Super::EndPlay(EndPlayReason);
}

void URRFGIVolumeComponent::BeginDestroy()
{
	ReleaseGpuData();
	ReleaseBakeBulk();
	Super::BeginDestroy();
}

bool URRFGIVolumeComponent::HasSavedBake() const
{
	if (SavedBakeBlob.Num() > 12)
	{
		return true;
	}
#if WITH_EDITOR
	if (!IsRunningCommandlet() && BakeId.IsValid())
	{
		const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / MakeSidecarRelativePath());
		return IFileManager::Get().FileSize(*Path) > 12;
	}
#endif
	return false;
}

int32 URRFGIVolumeComponent::GetSavedBlobBytes() const
{
	if (SavedBakeBlob.Num() > 12)
	{
		return SavedBakeBlob.Num();
	}
#if WITH_EDITOR
	if (!IsRunningCommandlet() && BakeId.IsValid())
	{
		const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / MakeSidecarRelativePath());
		const int64 Size = IFileManager::Get().FileSize(*Path);
		if (Size > 12)
		{
			return static_cast<int32>(FMath::Min(Size, static_cast<int64>(MAX_int32)));
		}
	}
#endif
	return SavedBakeBlob.Num();
}

void URRFGIVolumeComponent::RequestRealtimeLightRefresh()
{
	++RealtimeLightRefreshId;
	if (RealtimeLightRefreshId == 0)
	{
		RealtimeLightRefreshId = 1;
	}

	if (FModuleManager::Get().IsModuleLoaded(TEXT("RRFGI")))
	{
		if (TSharedPtr<FRRFGIViewExtension, ESPMode::ThreadSafe> Ext = FRRFGIModule::Get().GetViewExtension())
		{
			Ext->BeginPostBakeWarmup(48);
		}
	}
}

bool URRFGIVolumeComponent::CanUploadGpu() const
{
	return RRFGICanUploadGpu();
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

FBox URRFGIVolumeComponent::GetEvaluateBounds() const
{
	const FBox Captured = GetWorldBounds();
	const AVolume* VolumeOwner = Cast<AVolume>(GetOwner());
	if (!VolumeOwner)
	{
		return Captured;
	}
	const FBox ActorBox = VolumeOwner->GetBounds().GetBox();
	if (!ActorBox.IsValid || ActorBox.GetSize().GetMax() < 1.0f)
	{
		return Captured;
	}
	if (!Captured.IsValid || Captured.GetSize().GetMax() < 1.0f)
	{
		return ActorBox;
	}

	// A copied volume can keep another map's tiny AABB in the bake header while the
	// 3D grid was captured at this actor's size. Prefer the placed volume in that case.
	const float CapturedMax = Captured.GetSize().GetMax();
	const float ActorMax = ActorBox.GetSize().GetMax();
	if (Resolution.X >= 128 && CapturedMax < 800.0f && ActorMax > CapturedMax * 2.0f)
	{
		return ActorBox;
	}
	if (ActorMax > CapturedMax * 2.0f && Captured.GetVolume() > 1.0 && ActorBox.GetVolume() > Captured.GetVolume() * 8.0)
	{
		return ActorBox;
	}
	return Captured;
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
	bLumenSnapshotBake = false;
	IrradianceVolumeRHI.SafeRelease();
	VisibilityVolumeRHI.SafeRelease();
	PreviewIrrReadback.Reset();
	PreviewVisReadback.Reset();
	PendingPreviewCopy.Reset();
	PendingVolumeUpload.Reset();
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

FString URRFGIVolumeComponent::GetMapFolderName() const
{
	FString MapName = TEXT("Unsaved");
	if (const AActor* Owner = GetOwner())
	{
		if (const UPackage* Package = Owner->GetOutermost())
		{
			MapName = FPackageName::GetShortName(Package->GetName());
		}
	}
	FString Safe;
	Safe.Reserve(MapName.Len());
	for (const TCHAR Char : MapName)
	{
		Safe.AppendChar(FChar::IsAlnum(Char) || Char == TEXT('_') ? Char : TEXT('_'));
	}
	return Safe.IsEmpty() ? TEXT("Map") : Safe;
}

void URRFGIVolumeComponent::EnsureBakeId()
{
	if (HasAnyFlags(RF_ClassDefaultObject))
	{
		return;
	}
	if (!BakeId.IsValid())
	{
		AssignNewBakeId();
	}
	if (SavedBakeBlob.Num() > 12)
	{
		return;
	}
	for (TObjectIterator<URRFGIVolumeComponent> It; It; ++It)
	{
		URRFGIVolumeComponent* Other = *It;
		if (!Other || Other == this || Other->HasAnyFlags(RF_ClassDefaultObject))
		{
			continue;
		}
		if (Other->GetWorld() != GetWorld() || Other->BakeId != BakeId || !BakeId.IsValid())
		{
			continue;
		}
		UE_LOG(LogRRFGIBake, Warning,
			TEXT("RRF-GI: %s copied bake id from %s. New volume gets its own file."),
			*GetNameSafe(GetOwner()), *GetNameSafe(Other->GetOwner()));
		AssignNewBakeId();
		break;
	}
}

void URRFGIVolumeComponent::AssignNewBakeId()
{
	if (HasAnyFlags(RF_ClassDefaultObject))
	{
		return;
	}
	BakeId = FGuid::NewGuid();
	StoredBakeRelativePath.Reset();
	MarkOwnerDirty();
}

void URRFGIVolumeComponent::ResetBakeForEditorDuplicate()
{
	if (HasAnyFlags(RF_ClassDefaultObject))
	{
		return;
	}
	AssignNewBakeId();
	SavedBakeBlob.Reset();
	SavedVoxels.Reset();
	BakePreview.Reset();
	CapturedWorldBounds = FBox(ForceInit);
	ReleaseGpuData();
	ReleaseBakeBulk();
	bHasCustomBakePayload = 0;
	bHasStoredLook = false;
	bAppliedStoredLook = false;
	BakeSerial = 0;
	bLoggedMissingBake = false;
	if (ARRFGIVolume* Volume = Cast<ARRFGIVolume>(GetOwner()))
	{
		Volume->SavedGIFileSize = TEXT("Not stored");
		Volume->BakeSettings.SavedFileSize = TEXT("Not stored");
	}
}

void URRFGIVolumeComponent::PostDuplicate(EDuplicateMode::Type DuplicateMode)
{
	Super::PostDuplicate(DuplicateMode);
	if (DuplicateMode != EDuplicateMode::PIE)
	{
		ResetBakeForEditorDuplicate();
	}
}

#if WITH_EDITOR
void URRFGIVolumeComponent::PostEditImport()
{
	Super::PostEditImport();
	ResetBakeForEditorDuplicate();
}
#endif

FString URRFGIVolumeComponent::MakeSidecarRelativePath() const
{
	const FString MapName = GetMapFolderName();
	FString Id = BakeId.IsValid() ? BakeId.ToString(EGuidFormats::Digits) : TEXT("pending");
#if WITH_EDITOR
	if (!BakeId.IsValid())
	{
		if (const AActor* Owner = GetOwner())
		{
			Id = Owner->GetActorGuid().ToString(EGuidFormats::Digits);
		}
	}
#endif
	return FString::Printf(TEXT("Saved/RRFGI/%s/%s.rrfgi"), *MapName, *Id);
}

bool URRFGIVolumeComponent::SidecarPathBelongsHere(const FString& RelativePath) const
{
	if (RelativePath.IsEmpty())
	{
		return false;
	}
	const FString MapName = GetMapFolderName();
	if (!RelativePath.Contains(MapName))
	{
		return false;
	}
	if (BakeId.IsValid() && RelativePath.Contains(BakeId.ToString(EGuidFormats::Digits)))
	{
		return true;
	}
#if WITH_EDITOR
	if (const AActor* Owner = GetOwner())
	{
		return RelativePath.Contains(Owner->GetActorGuid().ToString(EGuidFormats::Digits));
	}
#endif
	return false;
}

FString URRFGIVolumeComponent::GetExternalBakePath() const
{
	TArray<FString, TInlineAllocator<12>> Candidates;
	auto AddCandidate = [&Candidates](const FString& Relative)
	{
		if (!Relative.IsEmpty())
		{
			Candidates.AddUnique(FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / Relative));
		}
	};

	AddCandidate(MakeSidecarRelativePath());
	if (SidecarPathBelongsHere(StoredBakeRelativePath))
	{
		AddCandidate(StoredBakeRelativePath);
	}
#if WITH_EDITOR
	if (const AActor* Owner = GetOwner())
	{
		const FString Guid = Owner->GetActorGuid().ToString(EGuidFormats::Digits);
		const FString MapName = GetMapFolderName();
		AddCandidate(FString::Printf(TEXT("Saved/RRFGI/%s/%s.rrfgi"), *MapName, *Guid));
		AddCandidate(FString::Printf(TEXT("Content/RRFGI/%s/%s.rrfgi"), *MapName, *Guid));
		AddCandidate(FString::Printf(TEXT("Content/RRFGI/%s_%s.rrfgi"), *MapName, *Guid));
		AddCandidate(FString::Printf(TEXT("Content/RRFGI/%s.rrfgi"), *Guid));
		if (BakeId.IsValid())
		{
			const FString Id = BakeId.ToString(EGuidFormats::Digits);
			AddCandidate(FString::Printf(TEXT("Saved/RRFGI/%s/%s.rrfgi"), *MapName, *Id));
			AddCandidate(FString::Printf(TEXT("Content/RRFGI/%s/%s.rrfgi"), *MapName, *Id));
			AddCandidate(FString::Printf(TEXT("Content/RRFGI/%s_%s.rrfgi"), *MapName, *Id));
		}
	}
#else
	if (BakeId.IsValid())
	{
		const FString MapName = GetMapFolderName();
		AddCandidate(FString::Printf(TEXT("Content/RRFGI/%s_%s.rrfgi"), *MapName, *BakeId.ToString(EGuidFormats::Digits)));
	}
#endif

	for (const FString& Path : Candidates)
	{
		if (IFileManager::Get().FileSize(*Path) > 12)
		{
			return Path;
		}
	}
	return Candidates.Num() > 0 ? Candidates[0] : FString();
}

bool URRFGIVolumeComponent::WriteExternalBakeFile()
{
#if !WITH_EDITOR
	return false;
#else
	if (IsRunningCommandlet() || SavedBakeBlob.Num() <= 12)
	{
		return false;
	}
	EnsureBakeId();
	StoredBakeRelativePath = MakeSidecarRelativePath();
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
	UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI wrote editor bake backup %s (%.2f MB)."), *Path, Written / (1024.0f * 1024.0f));
	return true;
#endif
}

bool URRFGIVolumeComponent::ReadExternalBakeFile()
{
#if !WITH_EDITOR
	return false;
#else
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
	UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI loaded editor bake backup %s (%d voxels, %d^3). Save the level to embed it for packaged builds."), *Path, Count, Dim);
	LoadStoredLookFromBlob();
	MarkOwnerDirty();
	return true;
#endif
}

bool URRFGIVolumeComponent::LoadExternalBakeIfNeeded()
{
#if WITH_EDITOR
	if (RRFGIIsDenseBakeBlob(SavedBakeBlob))
	{
		return true;
	}
	const FString Path = GetExternalBakePath();
	const int64 SidecarBytes = Path.IsEmpty() ? -1 : IFileManager::Get().FileSize(*Path);
	const bool bSidecarNewer = SidecarBytes > 12 && SidecarBytes != SavedBakeBlob.Num();
	if (SavedBakeBlob.Num() > 12 && !bSidecarNewer)
	{
		return true;
	}
	if (ReadExternalBakeFile())
	{
		return true;
	}
#endif
	return SavedBakeBlob.Num() > 12;
}

void URRFGIVolumeComponent::ReleaseBakeBulk()
{
	bHasBakeBulk = 0;
	SavedBakeBulk.RemoveBulkData();
}

void URRFGIVolumeComponent::CopyBulkToBlob()
{
	const int64 Size = SavedBakeBulk.GetBulkDataSize();
	if (Size <= 12 || Size > 128 * 1024 * 1024)
	{
		return;
	}
	SavedBakeBlob.SetNumUninitialized(static_cast<int32>(Size));
	if (const void* Data = SavedBakeBulk.LockReadOnly())
	{
		FMemory::Memcpy(SavedBakeBlob.GetData(), Data, static_cast<int32>(Size));
		SavedBakeBulk.Unlock();
	}
}

void URRFGIVolumeComponent::PreSave(FObjectPreSaveContext ObjectSaveContext)
{
	ReleaseBakeBulk();
	Super::PreSave(ObjectSaveContext);
}

void URRFGIVolumeComponent::Serialize(FArchive& Ar)
{
	const bool bPersistent = Ar.IsPersistent() && !Ar.IsTransacting();
	const bool bDuplicateAr = Ar.HasAnyPortFlags(PPF_Duplicate);

	// Save As loads the destination umap while we write. Extra bytes after Super::Serialize
	// (FByteBulkData, sidecar, raw payload) make UE 5.8 assert:
	// ScriptSerializationEndOffset != RelativeSerialOffset.
	// Keep the bake in the UPROPERTY TArray only. Never append after Super.
	if (Ar.IsSaving() && bPersistent)
	{
		ReleaseBakeBulk();
		bHasCustomBakePayload = 0;
	}

	int64 ScriptAbsEnd = INDEX_NONE;
	if (Ar.IsLoading() && bPersistent && !bDuplicateAr)
	{
		FLinkerLoad* Linker = static_cast<FLinkerLoad*>(GetLinker());
		if (!Linker)
		{
			Linker = static_cast<FLinkerLoad*>(Ar.GetLinker());
		}
		if (Linker && Linker->ExportMap.IsValidIndex(GetLinkerIndex()))
		{
			const FObjectExport& Export = Linker->ExportMap[GetLinkerIndex()];
			if (Export.ScriptSerializationEndOffset > 0)
			{
				ScriptAbsEnd = Export.SerialOffset + Export.ScriptSerializationEndOffset;
			}
		}
	}

	bool bSkippedScriptSlack = false;
	if (Ar.IsLoading() && ScriptAbsEnd > 0)
	{
		FRRFGISkipScriptSlackArchive SlackAr(Ar);
		SlackAr.Target = this;
		SlackAr.AbsoluteEnd = ScriptAbsEnd;
		SlackAr.bSkipped = &bSkippedScriptSlack;
		Super::Serialize(SlackAr);
	}
	else
	{
		Super::Serialize(Ar);
	}

	if (!Ar.IsLoading() || !bPersistent || bDuplicateAr)
	{
		return;
	}

	if (bHasBakeBulk && !bSkippedScriptSlack)
	{
		SavedBakeBulk.Serialize(Ar, this);
		CopyBulkToBlob();
		ReleaseBakeBulk();
	}
	else if (bHasBakeBulk)
	{
		ReleaseBakeBulk();
	}

	if (ScriptAbsEnd > 0 && Ar.Tell() < ScriptAbsEnd)
	{
		Ar.Seek(ScriptAbsEnd);
	}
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
	if (RRFGIIsDenseBakeBlob(SavedBakeBlob))
	{
		SavedVoxels.Reset();
		return true;
	}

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
	if (ARRFGIVolume* Volume = Cast<ARRFGIVolume>(GetOwner()))
	{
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
		return;
	}

	if (ARRFGIDetailVolume* Detail = Cast<ARRFGIDetailVolume>(GetOwner()))
	{
		StoredLook.Bake = Detail->BakeSettings;
		StoredLook.IntensityScale = Detail->IntensityScale;
		StoredLook.bEnabled = Detail->bEnabled;
		StoredLook.Preview = Detail->PreviewSettings;
		bHasStoredLook = true;
	}
}

void URRFGIVolumeComponent::LoadStoredLookFromBlob()
{
	FRRFGIStoredVolumeState FromBlob;
	if (RRFGIReadStoredState(SavedBakeBlob, FromBlob))
	{
		StoredLook = FromBlob;
		bHasStoredLook = true;
	}
}

void URRFGIVolumeComponent::ApplySettingsToOwner()
{
	if (!bHasStoredLook || bAppliedStoredLook)
	{
		return;
	}

	ARRFGIVolume* Volume = Cast<ARRFGIVolume>(GetOwner());
	if (Volume)
	{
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
		SetIntensityScale(StoredLook.IntensityScale);
		bAppliedStoredLook = true;
		UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI restored volume settings from bake file on %s."), *GetNameSafe(Volume));
		return;
	}

	if (ARRFGIDetailVolume* Detail = Cast<ARRFGIDetailVolume>(GetOwner()))
	{
		Detail->BakeSettings.Resolution = StoredLook.Bake.Resolution;
		Detail->IntensityScale = StoredLook.IntensityScale;
		Detail->bEnabled = StoredLook.bEnabled;
		SetIntensityScale(StoredLook.IntensityScale);
		bAppliedStoredLook = true;
		UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI restored detail volume settings from bake file on %s."), *GetNameSafe(Detail));
	}
}

void URRFGIVolumeComponent::RestoreGpuFromSaved()
{
	PollPendingGpuUpload();
	if (bHasGpuData || bRestoreInProgress || HasAnyFlags(RF_ClassDefaultObject))
	{
		return;
	}
	if (PendingVolumeUpload.IsValid())
	{
		return;
	}
	if (const UWorld* World = GetWorld())
	{
		if (!World->bIsWorldInitialized)
		{
			RequestGpuRestore();
			return;
		}
	}
	if (!CanUploadGpu())
	{
		RequestGpuRestore();
		return;
	}

	bRestoreInProgress = true;

#if WITH_EDITOR
	LoadExternalBakeIfNeeded();
#endif

	if (SavedBakeBlob.Num() <= 12)
	{
		bRestoreInProgress = false;
		if (!bLoggedMissingBake)
		{
			bLoggedMissingBake = true;
			UE_LOG(LogRRFGIBake, Warning,
				TEXT("RRF-GI: %s has no embedded bake. Capture, click Store GI, and save the level so editor reloads and packaged games can load it."),
				*GetNameSafe(GetOwner()));
		}
		SetComponentTickEnabled(false);
		return;
	}

	int32 Dim = 0;
	int32 Count = 0;
	int32 HeaderBytes = 0;
	FBox BlobBounds;
	if (!RRFGIParseBakeBlob(SavedBakeBlob, Dim, Count, HeaderBytes, BlobBounds))
	{
		bRestoreInProgress = false;
		UE_LOG(LogRRFGIBake, Warning, TEXT("RRF-GI: saved bake on %s is present but invalid."), *GetNameSafe(GetOwner()));
		SetComponentTickEnabled(false);
		return;
	}

	LoadStoredLookFromBlob();
	ApplySettingsToOwner();
	bLumenSnapshotBake = StoredLook.Bake.BakeSource == ERRFGIBakeSource::LumenSnapshot;

	TArray<FFloat16Color> Irradiance;
	TArray<FFloat16Color> Visibility;
	int32 DenseDim = 0;
	FBox DenseBounds;
	if (RRFGIUnpackDenseBake(SavedBakeBlob, Irradiance, Visibility, DenseDim, DenseBounds))
	{
		Resolution = FIntVector(DenseDim, DenseDim, DenseDim);
		SavedResolution = Resolution;
		if (DenseBounds.IsValid)
		{
			ApplyCapturedBounds(DenseBounds);
		}
		UploadVolume_RenderThread(Irradiance, Visibility, Resolution, false);
	}
	else
	{
		if (SavedVoxels.Num() == 0)
		{
			UnpackSavedBakeBlob();
		}
		if (SavedVoxels.Num() == 0 && !UnpackSavedBakeBlob())
		{
			bRestoreInProgress = false;
			UE_LOG(LogRRFGIBake, Warning, TEXT("RRF-GI: saved bake is present but could not be restored on %s."), *GetNameSafe(GetOwner()));
			SetComponentTickEnabled(false);
			return;
		}
		Resolution = SavedResolution.X >= 8 ? SavedResolution : FIntVector(Dim, Dim, Dim);
		ScatterSavedVoxels(Irradiance, Visibility);
		UploadVolume_RenderThread(Irradiance, Visibility, Resolution, false);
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

	if (PendingVolumeUpload.IsValid())
	{
		SetComponentTickEnabled(true);
		return;
	}

	bHasGpuData = IrradianceVolumeRHI.IsValid();
	bRestoreInProgress = false;
	if (!bHasGpuData)
	{
		RequestGpuRestore();
		return;
	}

	BakePreview.Reset();
	if (Resolution.X <= 128)
	{
		RRFGIEnqueuePreviewReadback(
			IrradianceVolumeRHI,
			VisibilityVolumeRHI,
			Resolution.X,
			PreviewIrrReadback,
			PreviewVisReadback,
			PreviewGridDim,
			PreviewReadbackCount);
	}

	const ARRFGIVolume* Volume = Cast<ARRFGIVolume>(GetOwner());
	const ARRFGIDetailVolume* Detail = Cast<ARRFGIDetailVolume>(GetOwner());
	if (SavedVoxels.Num() > 0)
	{
		RebuildBakePreview(Volume ? Volume->PreviewSettings : (Detail ? Detail->PreviewSettings : FRRFGIPreviewSettings()));
	}
	SavedVoxels.Empty();
	SetComponentTickEnabled(false);
	if (Volume)
	{
		SetIntensityScale(Volume->IntensityScale);
	}
	else if (Detail)
	{
		SetIntensityScale(Detail->IntensityScale);
	}
	const FBox EvalBox = GetEvaluateBounds();
	RequestRealtimeLightRefresh();
	UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI rebuilt GPU volume from saved bake %d^3 (%s) bounds %.0fx%.0fx%.0f."),
		Resolution.X, *GetNameSafe(GetOwner()),
		EvalBox.GetSize().X, EvalBox.GetSize().Y, EvalBox.GetSize().Z);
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
	if (RRFGIIsDenseBakeBlob(SavedBakeBlob) && SavedBakeBlob.Num() > 12)
	{
		WriteExternalBakeFile();
		MarkOwnerDirty();
		RRFGIRefreshOwnerFileSize(this);
		return true;
	}
	if (!bHasGpuData || !IrradianceVolumeRHI.IsValid())
	{
		UE_LOG(LogRRFGIBake, Warning, TEXT("RRF-GI Store GI skipped on %s: no live GPU bake. Capture first."), *GetNameSafe(GetOwner()));
		return false;
	}
	if (!RRFGIDenseStoreFits(Resolution.X))
	{
		UE_LOG(LogRRFGIBake, Error,
			TEXT("RRF-GI Store GI skipped on %s: live %d^3 is too large. Recapture at 256 or less."),
			*GetNameSafe(GetOwner()), Resolution.X);
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(0x5246474A, 10.0f, FColor::Red,
				FString::Printf(TEXT("RRF-GI: live %d^3 cannot be stored. Recapture at 256^3 or less."), Resolution.X));
		}
		return false;
	}

	TArray<FFloat16Color> Irradiance;
	TArray<FFloat16Color> Visibility;
	if (!RRFGIReadbackDenseVolume(IrradianceVolumeRHI, VisibilityVolumeRHI, Resolution.X, Irradiance, Visibility))
	{
		UE_LOG(LogRRFGIBake, Error, TEXT("RRF-GI Store GI could not copy the live GPU volume on %s. Previous bake was not overwritten."), *GetNameSafe(GetOwner()));
		return false;
	}

	CaptureSettingsFromOwner();
	TArray<uint8> Blob;
	if (!RRFGIPackDenseBake(Irradiance, Visibility, Resolution.X, GetWorldBounds(), StoredLook, Blob) || Blob.Num() <= 12)
	{
		UE_LOG(LogRRFGIBake, Error, TEXT("RRF-GI Store GI failed to pack the dense volume on %s."), *GetNameSafe(GetOwner()));
		return false;
	}
	SavedBakeBlob = MoveTemp(Blob);
	SavedResolution = Resolution;
	SavedVoxels.Empty();
	++BakeSerial;
	bHasBakeBulk = 0;
	bAppliedStoredLook = true;
	// Safe post-bake refresh: re-upload via the same path as project reload so the
	// live volume is not left on the raw GPU-bake UAV texture (that path looked flat
	// until save/load). Does not change lighting math.
	UploadVolume_RenderThread(Irradiance, Visibility, Resolution);
	if (!CapturedWorldBounds.IsValid)
	{
		if (const AVolume* VolumeOwner = Cast<AVolume>(GetOwner()))
		{
			ApplyCapturedBounds(VolumeOwner->GetBounds().GetBox());
		}
	}
	MarkOwnerDirty();
	if (UPackage* Package = GetOutermost())
	{
		Package->SetDirtyFlag(true);
	}
	WriteExternalBakeFile();
	RRFGIRefreshOwnerFileSize(this);
	UE_LOG(LogRRFGIBake, Display,
		TEXT("RRF-GI stored bake #%d (%d^3, %.2f MB) on %s."),
		BakeSerial, Resolution.X, SavedBakeBlob.Num() / (1024.0f * 1024.0f), *GetNameSafe(GetOwner()));
	return SavedBakeBlob.Num() > 12;
}

bool URRFGIVolumeComponent::StoreDenseCpu(const TArray<FFloat16Color>& Irradiance, const TArray<FFloat16Color>& Visibility)
{
	const int32 Dim = Resolution.X;
	if (Dim < 8 || Irradiance.Num() != Dim * Dim * Dim || Visibility.Num() != Irradiance.Num())
	{
		return false;
	}
	if (!RRFGIDenseStoreFits(Dim))
	{
		return false;
	}

	CaptureSettingsFromOwner();
	TArray<uint8> Blob;
	if (!RRFGIPackDenseBake(Irradiance, Visibility, Dim, GetWorldBounds(), StoredLook, Blob) || Blob.Num() <= 12)
	{
		UE_LOG(LogRRFGIBake, Error, TEXT("RRF-GI failed to pack Lumen snapshot on %s."), *GetNameSafe(GetOwner()));
		return false;
	}
	SavedBakeBlob = MoveTemp(Blob);
	SavedResolution = Resolution;
	SavedVoxels.Empty();
	++BakeSerial;
	bHasBakeBulk = 0;
	bAppliedStoredLook = true;
	UploadVolume_RenderThread(Irradiance, Visibility, Resolution, true);
	bHasGpuData = IrradianceVolumeRHI.IsValid();
	MarkOwnerDirty();
	if (UPackage* Package = GetOutermost())
	{
		Package->SetDirtyFlag(true);
	}
	WriteExternalBakeFile();
	SetComponentTickEnabled(!bHasGpuData);
	RRFGIRefreshOwnerFileSize(this);
	UE_LOG(LogRRFGIBake, Display,
		TEXT("RRF-GI stored Lumen snapshot #%d (%d^3, %.2f MB) on %s."),
		BakeSerial, Dim, SavedBakeBlob.Num() / (1024.0f * 1024.0f), *GetNameSafe(GetOwner()));
	return true;
}

void URRFGIVolumeComponent::CaptureFallbackField(const FBox& WorldBounds, const FRRFGIBakeSettings& Settings, const FRRFGIPreviewSettings& Preview, bool bHighResDetail)
{
	const FVector VolumeSize = WorldBounds.GetSize();
	const int32 Dim = (Settings.BakeSource == ERRFGIBakeSource::LumenSnapshot || bHighResDetail)
		? FMath::Clamp(Settings.Resolution, 8, RRFGI_MAX_SNAPSHOT_DIM)
		: RRFGIGpuVolumeDimForWorldBox(RRFGIRequestedBakeDim(Settings.Resolution), VolumeSize);
	Resolution = FIntVector(Dim, Dim, Dim);
	if (Settings.Resolution != Dim && GEngine)
	{
		GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 3, 10.0f, FColor::Cyan,
			FString::Printf(TEXT("RRF-GI: baking %d^3 (Voxel Grid %d is above the cap for this bake)."),
				Dim, Settings.Resolution));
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
		UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI bake: %d^3, %d rays, %d lights, GPU."),
			Dim, SampleCount, LightCount);
	}

	if (!World)
	{
		return;
	}

	{
		FScopedSlowTask Slow(3.0f, NSLOCTEXT("RRFGI", "CaptureGpu", "RRF-GI capture"));
		Slow.EnterProgressFrame(1.0f, NSLOCTEXT("RRFGI", "CaptureGpuBake", "GPU bake..."));
		const double StartTime = FPlatformTime::Seconds();
		FTextureRHIRef GpuIrradiance;
		FTextureRHIRef GpuVisibility;
		bool bGpuOk = false;
		if (Settings.BakeSource == ERRFGIBakeSource::LumenSnapshot)
		{
			TArray<FFloat16Color> SnapshotIrr;
			TArray<FFloat16Color> SnapshotVis;
			bGpuOk = RRFGILumenSnapshot::Capture(World, GetOwner(), WorldBounds, Dim, SnapshotIrr, SnapshotVis);
			if (bGpuOk)
			{
				ApplyCapturedBounds(WorldBounds);
				Resolution = FIntVector(Dim, Dim, Dim);
				bLumenSnapshotBake = true;
				BakePreview.Reset();
				bBakedLightShadows = Settings.bBakeLightShadows;
				if (ARRFGIVolume* VolumeOwner = Cast<ARRFGIVolume>(GetOwner()))
				{
					VolumeOwner->BakeSettings.Resolution = Dim;
				}
				const double ElapsedMs = (FPlatformTime::Seconds() - StartTime) * 1000.0;
				UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI Lumen snapshot bake finished in %.0f ms."), ElapsedMs);
				if (GEngine)
				{
					GEngine->AddOnScreenDebugMessage(0x52464749, 8.0f, FColor::Cyan,
						FString::Printf(TEXT("RRF-GI Lumen snapshot %.0f ms (%d^3). Save the level to keep it."), ElapsedMs, Dim));
				}
				Slow.EnterProgressFrame(1.0f, NSLOCTEXT("RRFGI", "CaptureGpuStore", "Storing GI..."));
				StoreDenseCpu(SnapshotIrr, SnapshotVis);
				RequestRealtimeLightRefresh();
				Slow.EnterProgressFrame(1.0f);
				return;
			}
		}
		else
		{
			bLumenSnapshotBake = false;
			const ARRFGIVolume* OwnerVolume = Cast<ARRFGIVolume>(Owner);
			if (!OwnerVolume)
			{
				OwnerVolume = RRFGIFindOverlappingParent(World, WorldBounds);
			}
			const FVector3f BounceStrength = OwnerVolume
				? FVector3f(OwnerVolume->Bounce.First, OwnerVolume->Bounce.Second, OwnerVolume->Bounce.Third)
				: FVector3f(0.45f, 0.32f, 0.18f);
			TArray<FBox> BlockBoxes;
			RRFGICollectBlockBoxes(World, WorldBounds, BlockBoxes);
			bGpuOk = RRFGIRunGpuBake(
				World,
				GetOwner(),
				WorldBounds,
				Settings,
				PackedLights,
				LightCount,
				SkyColor,
				GpuIrradiance,
				GpuVisibility,
				BounceStrength,
				BlockBoxes);
		}
		const double ElapsedMs = (FPlatformTime::Seconds() - StartTime) * 1000.0;
		if (bGpuOk && GpuIrradiance.IsValid())
		{
			UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI %s bake finished in %.0f ms."),
				Settings.BakeSource == ERRFGIBakeSource::LumenSnapshot ? TEXT("Lumen snapshot") : TEXT("GPU"),
				ElapsedMs);
			if (GEngine)
			{
				GEngine->AddOnScreenDebugMessage(0x52464749, 8.0f, FColor::Cyan,
					FString::Printf(TEXT("RRF-GI %s %.0f ms (%d^3). Save the level to keep it."),
						Settings.BakeSource == ERRFGIBakeSource::LumenSnapshot ? TEXT("Lumen snapshot") : TEXT("GPU bake"),
						ElapsedMs, Dim));
			}
			ApplyCapturedBounds(WorldBounds);
			if (ARRFGIVolume* VolumeOwner = Cast<ARRFGIVolume>(GetOwner()))
			{
				VolumeOwner->BakeSettings.Resolution = Dim;
			}
			IrradianceVolumeRHI = GpuIrradiance;
			VisibilityVolumeRHI = GpuVisibility;
			BakePreview.Reset();
			bHasGpuData = true;
			bBakedLightShadows = Settings.bBakeLightShadows;
			SetComponentTickEnabled(false);
			if (Dim <= 192)
			{
				RRFGIEnqueuePreviewReadback(
					IrradianceVolumeRHI,
					VisibilityVolumeRHI,
					Dim,
					PreviewIrrReadback,
					PreviewVisReadback,
					PreviewGridDim,
					PreviewReadbackCount);
			}
			Slow.EnterProgressFrame(1.0f, NSLOCTEXT("RRFGI", "CaptureGpuStore", "Storing GI..."));
			if (RRFGIDenseStoreFits(Dim) && StoreCapturedGI(Preview))
			{
				UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI GPU bake ready and stored (%s). Save the level to keep it after reopen."),
					*GetNameSafe(GetOwner()));
			}
			else
			{
				UE_LOG(LogRRFGIBake, Warning, TEXT("RRF-GI GPU bake is live but Store GI readback failed. Click Store GI before closing."));
			}
			RequestRealtimeLightRefresh();
			Slow.EnterProgressFrame(1.0f);
			return;
		}
		UE_LOG(LogRRFGIBake, Warning, TEXT("RRF-GI GPU bake failed (%.0f ms)."), ElapsedMs);
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(0x52464749, 8.0f, FColor::Red,
				TEXT("RRF-GI GPU bake failed. Check Output Log."));
		}
	}
}

void URRFGIVolumeComponent::PollPendingGpuUpload()
{
	if (!PendingVolumeUpload.IsValid())
	{
		return;
	}
	if (FPlatformAtomics::AtomicRead(&PendingVolumeUpload->bDone) == 0)
	{
		return;
	}
	IrradianceVolumeRHI = PendingVolumeUpload->IrradianceRHI;
	VisibilityVolumeRHI = PendingVolumeUpload->VisibilityRHI;
	PendingVolumeUpload.Reset();
	bHasGpuData = IrradianceVolumeRHI.IsValid();
	bRestoreInProgress = false;
	if (!bHasGpuData)
	{
		RequestGpuRestore();
		return;
	}

	BakePreview.Reset();
	if (Resolution.X <= 128)
	{
		RRFGIEnqueuePreviewReadback(
			IrradianceVolumeRHI,
			VisibilityVolumeRHI,
			Resolution.X,
			PreviewIrrReadback,
			PreviewVisReadback,
			PreviewGridDim,
			PreviewReadbackCount);
	}

	const ARRFGIVolume* Volume = Cast<ARRFGIVolume>(GetOwner());
	const ARRFGIDetailVolume* Detail = Cast<ARRFGIDetailVolume>(GetOwner());
	if (SavedVoxels.Num() > 0)
	{
		RebuildBakePreview(Volume ? Volume->PreviewSettings : (Detail ? Detail->PreviewSettings : FRRFGIPreviewSettings()));
	}
	SavedVoxels.Empty();
	if (Volume)
	{
		SetIntensityScale(Volume->IntensityScale);
	}
	else if (Detail)
	{
		SetIntensityScale(Detail->IntensityScale);
	}
	RequestRealtimeLightRefresh();
	StopRestoreTickIfIdle();
}

void URRFGIVolumeComponent::UploadVolume_RenderThread(
	const TArray<FFloat16Color>& Irradiance,
	const TArray<FFloat16Color>& Visibility,
	FIntVector Dims,
	bool bWaitForGpu)
{
	if (Dims.X < 8 || Irradiance.Num() != Dims.X * Dims.Y * Dims.Z)
	{
		return;
	}

	TSharedRef<FPendingVolumeUpload> Pending = MakeShared<FPendingVolumeUpload>();
	TSharedRef<TArray<FFloat16Color>> IrradianceCopy = MakeShared<TArray<FFloat16Color>>(Irradiance);
	TSharedRef<TArray<FFloat16Color>> VisibilityCopy = MakeShared<TArray<FFloat16Color>>(Visibility);
	static int32 UploadTextureId = 0;
	const int32 NameId = FPlatformAtomics::InterlockedIncrement(&UploadTextureId);

	ENQUEUE_RENDER_COMMAND(RRFGIUploadVolume)(
		[Pending, IrradianceCopy, VisibilityCopy, Dims, NameId](FRHICommandListImmediate& RHICmdList)
		{
			TCHAR IrrDebugName[80];
			TCHAR VisDebugName[80];
			FCString::Snprintf(IrrDebugName, UE_ARRAY_COUNT(IrrDebugName), TEXT("RRFGI.IrradianceVolume.%d"), NameId);
			FCString::Snprintf(VisDebugName, UE_ARRAY_COUNT(VisDebugName), TEXT("RRFGI.VisibilityVolume.%d"), NameId);

			FRHITextureCreateDesc IrradianceDesc = FRHITextureCreateDesc::Create3D(
				IrrDebugName,
				Dims.X,
				Dims.Y,
				Dims.Z,
				PF_FloatRGBA);
			IrradianceDesc.AddFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::UAV);
			Pending->IrradianceRHI = RHICmdList.CreateTexture(IrradianceDesc);

			FRHITextureCreateDesc VisibilityDesc = FRHITextureCreateDesc::Create3D(
				VisDebugName,
				Dims.X,
				Dims.Y,
				Dims.Z,
				PF_FloatRGBA);
			VisibilityDesc.AddFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::UAV);
			Pending->VisibilityRHI = RHICmdList.CreateTexture(VisibilityDesc);

			FUpdateTextureRegion3D Region(0, 0, 0, 0, 0, 0, Dims.X, Dims.Y, Dims.Z);
			const uint32 RowPitch = Dims.X * sizeof(FFloat16Color);
			const uint32 SlicePitch = RowPitch * Dims.Y;
			RHICmdList.UpdateTexture3D(Pending->IrradianceRHI, 0, Region, RowPitch, SlicePitch, reinterpret_cast<const uint8*>(IrradianceCopy->GetData()));
			RHICmdList.UpdateTexture3D(Pending->VisibilityRHI, 0, Region, RowPitch, SlicePitch, reinterpret_cast<const uint8*>(VisibilityCopy->GetData()));
			FPlatformAtomics::InterlockedExchange(&Pending->bDone, 1);
		});

	if (bWaitForGpu)
	{
		FlushRenderingCommands();
		IrradianceVolumeRHI = Pending->IrradianceRHI;
		VisibilityVolumeRHI = Pending->VisibilityRHI;
		return;
	}

	PendingVolumeUpload = Pending;
}
