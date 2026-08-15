#include "RRFGIVolumeComponent.h"
#include "RRFGISceneLights.h"
#include "RRFGISettings.h"
#include "RHICommandList.h"
#include "RenderingThread.h"
#include "RenderTargetPool.h"
#include "RHIStaticStates.h"
#include "TextureResource.h"
#include "Engine/World.h"
#include "UObject/UObjectIterator.h"
#include "Components/SkyLightComponent.h"
#include "CollisionQueryParams.h"
#include "Engine/EngineTypes.h"
#include "Async/ParallelFor.h"
#include "Misc/ScopedSlowTask.h"

DEFINE_LOG_CATEGORY_STATIC(LogRRFGIBake, Log, All);

namespace RRFGIBake
{
	int32 SampleCountForQuality(const FRRFGIBakeSettings& Settings)
	{
		if (Settings.MonteCarloSamples > 0)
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

	bool TraceVisibility(UWorld* World, const FVector& Start, const FVector& End, const FCollisionQueryParams& Params, FHitResult& OutHit)
	{
		return World->LineTraceSingleByChannel(OutHit, Start, End, ECC_Visibility, Params);
	}

	bool TraceBlocked(UWorld* World, const FVector& Start, const FVector& End, const FCollisionQueryParams& Params)
	{
		return World->LineTraceTestByChannel(Start, End, ECC_Visibility, Params);
	}
}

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
	if (CapturedWorldBounds.IsValid)
	{
		return CapturedWorldBounds;
	}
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
	BakePreview.Reset();
}

void URRFGIVolumeComponent::BuildBakePreview(
	const TArray<FFloat16Color>& Irradiance,
	const TArray<FFloat16Color>& Visibility,
	const FBox& WorldBounds,
	int32 Dim)
{
	BakePreview.Reset();
	const int32 Stride = FMath::Max(Dim / 16, 1);
	BakePreview.Reserve((Dim / Stride + 1) * (Dim / Stride + 1) * (Dim / Stride + 1));

	for (int32 Z = 0; Z < Dim; Z += Stride)
	{
		for (int32 Y = 0; Y < Dim; Y += Stride)
		{
			for (int32 X = 0; X < Dim; X += Stride)
			{
				const int32 Index = X + Y * Dim + Z * Dim * Dim;
				const FVector Local(
					(static_cast<float>(X) + 0.5f) / Dim,
					(static_cast<float>(Y) + 0.5f) / Dim,
					(static_cast<float>(Z) + 0.5f) / Dim);
				FRRFGIBakePreviewPoint Point;
				Point.Position = WorldBounds.Min + Local * (WorldBounds.Max - WorldBounds.Min);
				Point.Irradiance = FLinearColor(Irradiance[Index]);
				Point.AmbientOcclusion = FMath::Clamp(FLinearColor(Visibility[Index]).A, 0.0f, 1.0f);
				BakePreview.Add(Point);
			}
		}
	}
}

void URRFGIVolumeComponent::CaptureFallbackField(const FBox& WorldBounds, const FRRFGIBakeSettings& Settings)
{
	const int32 Dim = FMath::Clamp(Settings.Resolution, 8, 256);
	Resolution = FIntVector(Dim, Dim, Dim);

	TArray<FFloat16Color> Irradiance;
	TArray<FFloat16Color> Visibility;
	Irradiance.SetNumZeroed(Dim * Dim * Dim);
	Visibility.SetNumZeroed(Dim * Dim * Dim);

	UWorld* World = GetWorld();
	AActor* Owner = GetOwner();
	FLinearColor SkyColor = FLinearColor(0.02f, 0.022f, 0.03f);
	FRRFGIPackedLight PackedLights[16];
	int32 LightCount = 0;
	const URRFGISettings* PluginSettings = GetDefault<URRFGISettings>();
	const int32 MaxLights = PluginSettings ? FMath::Clamp(PluginSettings->MaxDynamicLights, 1, 16) : 16;
	const bool bReplaceLumen = PluginSettings ? PluginSettings->bReplaceLumen : true;
	const float BounceScale = bReplaceLumen ? 0.22f : 0.04f;
	const int32 SampleCount = RRFGIBake::SampleCountForQuality(Settings);
	const float RayLength = FMath::Clamp(Settings.OcclusionRayLength, 40.0f, 800.0f);
	const float AOContrast = FMath::Clamp(Settings.AOContrast, 0.5f, 3.0f);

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
		UE_LOG(LogRRFGIBake, Display, TEXT("RRF-GI Monte Carlo bake: %d^3, %d rays, %d lights, ray %.0f cm."),
			Dim, SampleCount, LightCount, RayLength);
	}

	FCollisionQueryParams TraceParams(SCENE_QUERY_STAT(RRFGIBake), false, Owner);
	TraceParams.bReturnPhysicalMaterial = false;

	const FVector VolumeMin = WorldBounds.Min;
	const FVector VolumeSize = WorldBounds.Max - WorldBounds.Min;
	const bool bMonteCarlo = Settings.bMonteCarlo && World != nullptr;
	const bool bSoftShadows = Settings.bSoftAreaShadows;

	auto BakeCell = [&](int32 X, int32 Y, int32 Z)
	{
		const int32 Index = X + Y * Dim + Z * Dim * Dim;
		const FVector Local(
			(static_cast<float>(X) + 0.5f) / Dim,
			(static_cast<float>(Y) + 0.5f) / Dim,
			(static_cast<float>(Z) + 0.5f) / Dim);
		const FVector WorldPos = VolumeMin + Local * VolumeSize;
		const FVector3f WorldPos3(WorldPos);

		if (!bMonteCarlo)
		{
			FLinearColor Cell = SkyColor * 0.25f;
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
		float MinCardinalDist = RayLength;
		for (int32 C = 0; C < 6; ++C)
		{
			FHitResult Hit;
			const FVector End = WorldPos + Cardinal[C] * 6.0f;
			if (RRFGIBake::TraceVisibility(World, WorldPos, End, TraceParams, Hit))
			{
				++SolidHits;
				MinCardinalDist = FMath::Min(MinCardinalDist, Hit.Distance);
			}
		}

		if (SolidHits >= 4)
		{
			Irradiance[Index] = FFloat16Color(FLinearColor::Black);
			Visibility[Index] = FFloat16Color(FLinearColor(0.5f, 0.5f, 1.0f, 0.0f));
			return;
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
			if (RRFGIBake::TraceVisibility(World, Start, End, TraceParams, Hit))
			{
				const float T = FMath::Clamp(Hit.Distance / RayLength, 0.0f, 1.0f);
				OcclusionSum += 1.0f - T;
				const float Ndot = FMath::Clamp(FVector::DotProduct(-RayDir, Hit.ImpactNormal), 0.0f, 1.0f);
				IrradianceSum += SkyColor * (0.18f * Ndot * T);
			}
			else
			{
				IrradianceSum += SkyColor;
			}
		}

		const float InvSamples = 1.0f / static_cast<float>(SampleCount);
		float AO = 1.0f - (OcclusionSum * InvSamples);
		const float Proximity = FMath::Clamp(MinCardinalDist / FMath::Max(RayLength * 0.35f, 1.0f), 0.0f, 1.0f);
		AO *= FMath::Lerp(0.15f, 1.0f, Proximity);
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
			const int32 ShadowRays = (bSoftShadows && Type > 1.5f && Light.ColorSpot.W > 4.0f) ? 4 : 1;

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
						const float Radius = Light.ColorSpot.W;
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

		IrradianceSum *= FMath::Lerp(0.35f, 1.0f, AO);
		IrradianceSum.R = FMath::Clamp(IrradianceSum.R, 0.0f, 16.0f);
		IrradianceSum.G = FMath::Clamp(IrradianceSum.G, 0.0f, 16.0f);
		IrradianceSum.B = FMath::Clamp(IrradianceSum.B, 0.0f, 16.0f);

		Irradiance[Index] = FFloat16Color(IrradianceSum);
		Visibility[Index] = FFloat16Color(FLinearColor(
			DominantDir.X * 0.5f + 0.5f,
			DominantDir.Y * 0.5f + 0.5f,
			DominantDir.Z * 0.5f + 0.5f,
			AO));
	};

	if (bMonteCarlo)
	{
		FScopedSlowTask SlowTask(Dim, NSLOCTEXT("RRFGI", "MonteCarloBake", "RRF-GI Monte Carlo bake (corners, occlusion, soft shadows)"));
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

	const FVector Extent = WorldBounds.GetExtent();
	CapturedWorldBounds = WorldBounds;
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

	if (bMonteCarlo)
	{
		BlurVolumeField(Irradiance, Visibility, Dim);
	}

	BuildBakePreview(Irradiance, Visibility, WorldBounds, Dim);
	UploadVolume_RenderThread(Irradiance, Visibility, Resolution);
	bHasGpuData = true;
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
					const float CenterAO = FLinearColor(Visibility[Center]).A;
					if (CenterAO <= 0.02f)
					{
						IrradianceBlur[Center] = Irradiance[Center];
						VisibilityBlur[Center] = Visibility[Center];
						continue;
					}

					FLinearColor Irr = FLinearColor::Transparent;
					FLinearColor Vis = FLinearColor::Transparent;
					float WeightSum = 0.0f;
					for (int32 K = 0; K < 3; ++K)
					{
						const int32 Offset = Offsets[K];
						const int32 SX = Axis == 0 ? X + Offset : X;
						const int32 SY = Axis == 1 ? Y + Offset : Y;
						const int32 SZ = Axis == 2 ? Z + Offset : Z;
						const int32 SampleIndex = IndexOf(SX, SY, SZ);
						const FLinearColor SampleVis(Visibility[SampleIndex]);
						if (SampleVis.A <= 0.02f)
						{
							continue;
						}
						const float W = Kernel[K] * SampleVis.A;
						Irr += FLinearColor(Irradiance[SampleIndex]) * W;
						Vis += SampleVis * W;
						WeightSum += W;
					}
					if (WeightSum > 1e-4f)
					{
						IrradianceBlur[Center] = FFloat16Color(Irr / WeightSum);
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
