#include "RRFGIVolumeComponent.h"
#include "RHICommandList.h"
#include "RenderingThread.h"
#include "RenderTargetPool.h"
#include "RHIStaticStates.h"
#include "TextureResource.h"
#include "Engine/World.h"
#include "UObject/UObjectIterator.h"
#include "Components/SkyLightComponent.h"
#include "Components/DirectionalLightComponent.h"

URRFGIVolumeComponent::URRFGIVolumeComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void URRFGIVolumeComponent::BeginPlay()
{
	Super::BeginPlay();
}

void URRFGIVolumeComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ReleaseGpuData();
	Super::EndPlay(EndPlayReason);
}

void URRFGIVolumeComponent::BeginDestroy()
{
	ReleaseGpuData();
	Super::BeginDestroy();
}

FBox URRFGIVolumeComponent::GetWorldBounds() const
{
	if (const AActor* Owner = GetOwner())
	{
		return Owner->GetComponentsBoundingBox(true);
	}
	return FBox(ForceInit);
}

void URRFGIVolumeComponent::ReleaseGpuData()
{
	bHasGpuData = false;
	IrradianceVolumeRHI.SafeRelease();
	VisibilityVolumeRHI.SafeRelease();
}

void URRFGIVolumeComponent::CaptureFallbackField(const FBox& WorldBounds, const FRRFGIBakeSettings& Settings)
{
	const int32 Dim = FMath::Clamp(Settings.Resolution, 4, 128);
	Resolution = FIntVector(Dim, Dim, Dim);

	TArray<FFloat16Color> Irradiance;
	TArray<FFloat16Color> Visibility;
	Irradiance.SetNumZeroed(Dim * Dim * Dim);
	Visibility.SetNumZeroed(Dim * Dim * Dim);

	FLinearColor Ambient = FLinearColor(0.02f, 0.022f, 0.03f);
	FVector3f DominantDir = FVector3f::UpVector;

	if (const UWorld* World = GetWorld())
	{
		for (TObjectIterator<USkyLightComponent> It; It; ++It)
		{
			if (*It && (*It)->GetWorld() == World && (*It)->IsVisible())
			{
				Ambient += (*It)->GetLightColor() * ((*It)->Intensity * 0.04f);
				break;
			}
		}

		for (TObjectIterator<UDirectionalLightComponent> It; It; ++It)
		{
			if (*It && (*It)->GetWorld() == World && (*It)->IsVisible())
			{
				DominantDir = -FVector3f((*It)->GetDirection());
				Ambient += (*It)->GetColoredLightBrightness() * 0.12f;
				break;
			}
		}
	}

	const FVector Extent = WorldBounds.GetExtent();

	for (int32 Z = 0; Z < Dim; ++Z)
	{
		for (int32 Y = 0; Y < Dim; ++Y)
		{
			for (int32 X = 0; X < Dim; ++X)
			{
				const FVector Local(
					(static_cast<float>(X) + 0.5f) / Dim,
					(static_cast<float>(Y) + 0.5f) / Dim,
					(static_cast<float>(Z) + 0.5f) / Dim);
				const FVector WorldPos = WorldBounds.Min + Local * (WorldBounds.Max - WorldBounds.Min);

				const float Height = static_cast<float>(Z) / FMath::Max(1, Dim - 1);
				const float Corner = FVector2D(Local.X - 0.5f, Local.Y - 0.5f).Size() * 2.0f;
				const float WallBoost = FMath::Clamp(Corner, 0.0f, 1.0f);
				const float FloorBoost = 1.0f - Height;

				FLinearColor Cell = Ambient * (0.65f + 0.45f * FloorBoost + 0.2f * WallBoost);
				const int32 Index = X + Y * Dim + Z * Dim * Dim;
				Irradiance[Index] = FFloat16Color(Cell);
				Visibility[Index] = FFloat16Color(FLinearColor(DominantDir.X * 0.5f + 0.5f, DominantDir.Y * 0.5f + 0.5f, DominantDir.Z * 0.5f + 0.5f, 1.0f));
			}
		}
	}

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

	UploadVolume_RenderThread(Irradiance, Visibility, Resolution);
	bHasGpuData = true;
}

void URRFGIVolumeComponent::UploadVolume_RenderThread(
	const TArray<FFloat16Color>& Irradiance,
	const TArray<FFloat16Color>& Visibility,
	FIntVector Dims)
{
	TArray<FFloat16Color> IrradianceCopy = Irradiance;
	TArray<FFloat16Color> VisibilityCopy = Visibility;

	ENQUEUE_RENDER_COMMAND(RRFGIUploadVolume)(
		[this, IrradianceCopy, VisibilityCopy, Dims](FRHICommandListImmediate& RHICmdList)
		{
			FRHITextureCreateDesc IrradianceDesc = FRHITextureCreateDesc::Create3D(
				TEXT("RRFGI.IrradianceVolume"),
				Dims.X,
				Dims.Y,
				Dims.Z,
				PF_FloatRGBA);
			IrradianceDesc.AddFlags(ETextureCreateFlags::ShaderResource);
			IrradianceVolumeRHI = RHICreateTexture(IrradianceDesc);

			FRHITextureCreateDesc VisibilityDesc = FRHITextureCreateDesc::Create3D(
				TEXT("RRFGI.VisibilityVolume"),
				Dims.X,
				Dims.Y,
				Dims.Z,
				PF_FloatRGBA);
			VisibilityDesc.AddFlags(ETextureCreateFlags::ShaderResource);
			VisibilityVolumeRHI = RHICreateTexture(VisibilityDesc);

			FUpdateTextureRegion3D Region(0, 0, 0, 0, 0, 0, Dims.X, Dims.Y, Dims.Z);
			const uint32 RowPitch = Dims.X * sizeof(FFloat16Color);
			const uint32 SlicePitch = RowPitch * Dims.Y;

			RHIUpdateTexture3D(IrradianceVolumeRHI, 0, Region, RowPitch, SlicePitch, reinterpret_cast<const uint8*>(IrradianceCopy.GetData()));
			RHIUpdateTexture3D(VisibilityVolumeRHI, 0, Region, RowPitch, SlicePitch, reinterpret_cast<const uint8*>(VisibilityCopy.GetData()));
		});
}
