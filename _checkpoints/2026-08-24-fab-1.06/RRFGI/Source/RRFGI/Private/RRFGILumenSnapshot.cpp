// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGILumenSnapshot.h"
#include "RRFGIVolume.h"

#include "Components/SceneCaptureComponent2D.h"
#include "Engine/SceneCapture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Engine/Scene.h"
#include "HAL/PlatformAtomics.h"
#include "Math/RotationMatrix.h"
#include "Misc/ScopedSlowTask.h"
#include "ShowFlags.h"
#include "TextureResource.h"
#include "UObject/UObjectIterator.h"
#include "UnrealClient.h"

DEFINE_LOG_CATEGORY_STATIC(LogRRFGILumenSnapshot, Log, All);

namespace RRFGILumenSnapshot
{
	static int32 GCapturing = 0;

	bool IsCapturing()
	{
		return GCapturing > 0;
	}

	FCaptureScope::FCaptureScope()
	{
		FPlatformAtomics::InterlockedIncrement(&GCapturing);
	}

	FCaptureScope::~FCaptureScope()
	{
		FPlatformAtomics::InterlockedDecrement(&GCapturing);
	}

	static UTextureRenderTarget2D* MakeRT(int32 Size, EPixelFormat Format)
	{
		UTextureRenderTarget2D* RT = NewObject<UTextureRenderTarget2D>(GetTransientPackage());
		RT->RenderTargetFormat = RTF_RGBA16f;
		RT->ClearColor = FLinearColor::Black;
		RT->bAutoGenerateMips = false;
		RT->InitCustomFormat(Size, Size, Format, true);
		RT->UpdateResourceImmediate(true);
		return RT;
	}

	static bool ReadRT(UTextureRenderTarget2D* RT, TArray<FLinearColor>& Out)
	{
		Out.Reset();
		if (!RT)
		{
			return false;
		}
		FTextureRenderTargetResource* Resource = RT->GameThread_GetRenderTargetResource();
		if (!Resource)
		{
			return false;
		}
		FReadSurfaceDataFlags Flags(RCM_MinMax);
		Flags.SetLinearToGamma(false);
		Resource->ReadLinearColorPixels(Out, Flags);
		return Out.Num() == RT->SizeX * RT->SizeY;
	}

	static float DepthToCm(float Raw, float MaxDistance)
	{
		if (!FMath::IsFinite(Raw) || Raw < 1.0f || Raw > MaxDistance * 1.05f)
		{
			return -1.0f;
		}
		return Raw;
	}

	static int32 VoxelIndex(int32 X, int32 Y, int32 Z, int32 Dim)
	{
		return (Z * Dim + Y) * Dim + X;
	}

	/** Spread each Lumen hit across 8 cells so occupancy is dense instead of one cube per pixel. */
	static void SplatTrilinear(
		TArray<FVector3f>& AccExitant,
		TArray<FVector3f>& AccAlbedo,
		TArray<float>& AccWeight,
		int32 Dim,
		const FVector& VoxelF,
		const FVector3f& Lit,
		const FVector3f& Alb)
	{
		const FVector C = VoxelF - FVector(0.5);
		const int32 X0 = FMath::FloorToInt(C.X);
		const int32 Y0 = FMath::FloorToInt(C.Y);
		const int32 Z0 = FMath::FloorToInt(C.Z);
		const float Fx = static_cast<float>(C.X - static_cast<double>(X0));
		const float Fy = static_cast<float>(C.Y - static_cast<double>(Y0));
		const float Fz = static_cast<float>(C.Z - static_cast<double>(Z0));
		for (int32 DZ = 0; DZ <= 1; ++DZ)
		{
			const float Wz = (DZ == 0) ? (1.0f - Fz) : Fz;
			const int32 Z = Z0 + DZ;
			if (Z < 0 || Z >= Dim)
			{
				continue;
			}
			for (int32 DY = 0; DY <= 1; ++DY)
			{
				const float Wy = (DY == 0) ? (1.0f - Fy) : Fy;
				const int32 Y = Y0 + DY;
				if (Y < 0 || Y >= Dim)
				{
					continue;
				}
				for (int32 DX = 0; DX <= 1; ++DX)
				{
					const float Wx = (DX == 0) ? (1.0f - Fx) : Fx;
					const int32 X = X0 + DX;
					if (X < 0 || X >= Dim)
					{
						continue;
					}
					const float W = Wx * Wy * Wz;
					if (W < 1e-4f)
					{
						continue;
					}
					const int32 I = VoxelIndex(X, Y, Z, Dim);
					AccExitant[I] += Lit * W;
					AccAlbedo[I] += Alb * W;
					AccWeight[I] += W;
				}
			}
		}
	}

	static FVector3f EstimateNormal(int32 X, int32 Y, int32 Z, int32 Dim, const TArray<float>& Weight)
	{
		auto Occ = [&](int32 IX, int32 IY, int32 IZ) -> float
		{
			if (IX < 0 || IY < 0 || IZ < 0 || IX >= Dim || IY >= Dim || IZ >= Dim)
			{
				return 0.0f;
			}
			return Weight[VoxelIndex(IX, IY, IZ, Dim)] > 0.0f ? 1.0f : 0.0f;
		};
		FVector3f N(
			Occ(X - 1, Y, Z) - Occ(X + 1, Y, Z),
			Occ(X, Y - 1, Z) - Occ(X, Y + 1, Z),
			Occ(X, Y, Z - 1) - Occ(X, Y, Z + 1));
		const float Len = N.Length();
		return Len > 1e-4f ? N / Len : FVector3f(0.0f, 0.0f, 1.0f);
	}

	static FVector3f FibonacciDir(int32 Index, int32 Count)
	{
		const float Phi = 3.14159265f * (3.0f - FMath::Sqrt(5.0f));
		const float Y = 1.0f - ((static_cast<float>(Index) + 0.5f) / static_cast<float>(Count)) * 2.0f;
		const float Radius = FMath::Sqrt(FMath::Max(0.0f, 1.0f - Y * Y));
		const float Theta = Phi * static_cast<float>(Index);
		return FVector3f(FMath::Cos(Theta) * Radius, Y, FMath::Sin(Theta) * Radius);
	}

	static bool TraceSurface(
		int32 OX, int32 OY, int32 OZ,
		FVector3f Dir,
		int32 Dim,
		const TArray<float>& Weight,
		int32& OutHit)
	{
		const float Len = Dir.Length();
		if (Len < 1e-5f)
		{
			return false;
		}
		Dir /= Len;
		FVector3f Pos(
			static_cast<float>(OX) + 0.5f + Dir.X * 0.55f,
			static_cast<float>(OY) + 0.5f + Dir.Y * 0.55f,
			static_cast<float>(OZ) + 0.5f + Dir.Z * 0.55f);
		const int32 StepX = Dir.X >= 0.0f ? 1 : -1;
		const int32 StepY = Dir.Y >= 0.0f ? 1 : -1;
		const int32 StepZ = Dir.Z >= 0.0f ? 1 : -1;
		const FVector3f TDelta(
			FMath::Abs(Dir.X) > 1e-8f ? FMath::Abs(1.0f / Dir.X) : 1e30f,
			FMath::Abs(Dir.Y) > 1e-8f ? FMath::Abs(1.0f / Dir.Y) : 1e30f,
			FMath::Abs(Dir.Z) > 1e-8f ? FMath::Abs(1.0f / Dir.Z) : 1e30f);
		int32 CX = FMath::FloorToInt(Pos.X);
		int32 CY = FMath::FloorToInt(Pos.Y);
		int32 CZ = FMath::FloorToInt(Pos.Z);
		float TMaxX = FMath::Abs(Dir.X) > 1e-8f
			? ((StepX > 0 ? (static_cast<float>(CX) + 1.0f - Pos.X) : (Pos.X - static_cast<float>(CX))) * TDelta.X)
			: 1e30f;
		float TMaxY = FMath::Abs(Dir.Y) > 1e-8f
			? ((StepY > 0 ? (static_cast<float>(CY) + 1.0f - Pos.Y) : (Pos.Y - static_cast<float>(CY))) * TDelta.Y)
			: 1e30f;
		float TMaxZ = FMath::Abs(Dir.Z) > 1e-8f
			? ((StepZ > 0 ? (static_cast<float>(CZ) + 1.0f - Pos.Z) : (Pos.Z - static_cast<float>(CZ))) * TDelta.Z)
			: 1e30f;
		const int32 MaxSteps = Dim * 3;
		for (int32 S = 0; S < MaxSteps; ++S)
		{
			if (CX < 0 || CY < 0 || CZ < 0 || CX >= Dim || CY >= Dim || CZ >= Dim)
			{
				return false;
			}
			if (Weight[VoxelIndex(CX, CY, CZ, Dim)] > 0.0f && (CX != OX || CY != OY || CZ != OZ))
			{
				OutHit = VoxelIndex(CX, CY, CZ, Dim);
				return true;
			}
			if (TMaxX < TMaxY)
			{
				if (TMaxX < TMaxZ)
				{
					CX += StepX;
					TMaxX += TDelta.X;
				}
				else
				{
					CZ += StepZ;
					TMaxZ += TDelta.Z;
				}
			}
			else if (TMaxY < TMaxZ)
			{
				CY += StepY;
				TMaxY += TDelta.Y;
			}
			else
			{
				CZ += StepZ;
				TMaxZ += TDelta.Z;
			}
		}
		return false;
	}

	/** Extra 2nd–5th bounces: hit exitant (irradiance * albedo) is added as incoming on the receiver. */
	static void BounceColored(
		TArray<FVector3f>& Irradiance,
		const TArray<FVector3f>& Albedo,
		const TArray<float>& Weight,
		int32 Dim)
	{
		TArray<int32> Surfaces;
		Surfaces.Reserve(Irradiance.Num() / 8);
		for (int32 I = 0; I < Irradiance.Num(); ++I)
		{
			if (Weight[I] > 0.0f)
			{
				Surfaces.Add(I);
			}
		}
		if (Surfaces.Num() < 8)
		{
			return;
		}

		const int32 Samples = 16;
		const float BounceK[4] = { 0.72f, 0.44f, 0.26f, 0.15f };
		for (int32 Bounce = 0; Bounce < 4; ++Bounce)
		{
			TArray<FVector3f> Add;
			Add.SetNumZeroed(Irradiance.Num());
			for (int32 I : Surfaces)
			{
				const int32 X = I % Dim;
				const int32 Y = (I / Dim) % Dim;
				const int32 Z = I / (Dim * Dim);
				const FVector3f Normal = EstimateNormal(X, Y, Z, Dim, Weight);
				const FVector3f Tangent = FMath::Abs(Normal.Y) < 0.999f
					? FVector3f::CrossProduct(Normal, FVector3f(0, 1, 0)).GetSafeNormal()
					: FVector3f::CrossProduct(Normal, FVector3f(1, 0, 0)).GetSafeNormal();
				const FVector3f Bitangent = FVector3f::CrossProduct(Normal, Tangent);
				FVector3f Incoming = FVector3f::ZeroVector;
				for (int32 S = 0; S < Samples; ++S)
				{
					const FVector3f Fib = FibonacciDir(S, Samples);
					FVector3f Dir = Tangent * Fib.X + Bitangent * Fib.Z + Normal * FMath::Abs(Fib.Y);
					Dir.Normalize();
					const float Cosine = FMath::Max(FVector3f::DotProduct(Dir, Normal), 0.06f);
					int32 Hit = INDEX_NONE;
					if (!TraceSurface(X, Y, Z, Dir, Dim, Weight, Hit))
					{
						continue;
					}
					FVector3f HitAlbedo = Albedo[Hit];
					if (HitAlbedo.GetMax() < 0.02f)
					{
						HitAlbedo = FVector3f(0.4f, 0.4f, 0.4f);
					}
					Incoming += (Irradiance[Hit] * HitAlbedo) * Cosine;
				}
				Add[I] = Incoming / static_cast<float>(Samples);
			}
			const float K = BounceK[Bounce];
			for (int32 I : Surfaces)
			{
				Irradiance[I] += Add[I] * K;
				Irradiance[I].X = FMath::Clamp(Irradiance[I].X, 0.0f, 16.0f);
				Irradiance[I].Y = FMath::Clamp(Irradiance[I].Y, 0.0f, 16.0f);
				Irradiance[I].Z = FMath::Clamp(Irradiance[I].Z, 0.0f, 16.0f);
			}
		}
	}

	static void DensifyAndSmooth(TArray<FVector3f>& Irradiance, TArray<float>& Weight, int32 Dim, FScopedSlowTask& Slow)
	{
		const int32 N = Dim * Dim * Dim;
		if (Irradiance.Num() != N || Weight.Num() != N || Dim < 8)
		{
			return;
		}
		auto Idx = [Dim](int32 X, int32 Y, int32 Z)
		{
			return (Z * Dim + Y) * Dim + X;
		};
		TArray<FVector3f> NextIrr;
		TArray<float> NextW;
		NextIrr.SetNum(N);
		NextW.SetNum(N);
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			for (int32 Z = 0; Z < Dim; ++Z)
			{
				if ((Z & 15) == 0)
				{
					Slow.EnterProgressFrame(0.0f);
				}
				for (int32 Y = 0; Y < Dim; ++Y)
				{
					for (int32 X = 0; X < Dim; ++X)
					{
						const int32 I = Idx(X, Y, Z);
						if (Weight[I] > 0.0f)
						{
							NextIrr[I] = Irradiance[I];
							NextW[I] = 1.0f;
							continue;
						}
						FVector3f Acc = FVector3f::ZeroVector;
						float Wsum = 0.0f;
						for (int32 DZ = -1; DZ <= 1; ++DZ)
						{
							for (int32 DY = -1; DY <= 1; ++DY)
							{
								for (int32 DX = -1; DX <= 1; ++DX)
								{
									if (DX == 0 && DY == 0 && DZ == 0)
									{
										continue;
									}
									const int32 NX = X + DX;
									const int32 NY = Y + DY;
									const int32 NZ = Z + DZ;
									if (NX < 0 || NY < 0 || NZ < 0 || NX >= Dim || NY >= Dim || NZ >= Dim)
									{
										continue;
									}
									const int32 J = Idx(NX, NY, NZ);
									if (Weight[J] <= 0.0f)
									{
										continue;
									}
									const float Wij = 1.0f / static_cast<float>(DX * DX + DY * DY + DZ * DZ);
									Acc += Irradiance[J] * Wij;
									Wsum += Wij;
								}
							}
						}
						if (Wsum > 1e-4f)
						{
							NextIrr[I] = Acc / Wsum;
							NextW[I] = 1.0f;
						}
						else
						{
							NextIrr[I] = FVector3f::ZeroVector;
							NextW[I] = 0.0f;
						}
					}
				}
			}
			Irradiance = NextIrr;
			Weight = NextW;
		}

		for (int32 Z = 0; Z < Dim; ++Z)
		{
			for (int32 Y = 0; Y < Dim; ++Y)
			{
				for (int32 X = 0; X < Dim; ++X)
				{
					const int32 I = Idx(X, Y, Z);
					if (Weight[I] <= 0.0f)
					{
						NextIrr[I] = FVector3f::ZeroVector;
						continue;
					}
					FVector3f Acc = FVector3f::ZeroVector;
					float Wsum = 0.0f;
					for (int32 DZ = -1; DZ <= 1; ++DZ)
					{
						for (int32 DY = -1; DY <= 1; ++DY)
						{
							for (int32 DX = -1; DX <= 1; ++DX)
							{
								const int32 NX = X + DX;
								const int32 NY = Y + DY;
								const int32 NZ = Z + DZ;
								if (NX < 0 || NY < 0 || NZ < 0 || NX >= Dim || NY >= Dim || NZ >= Dim)
								{
									continue;
								}
								const int32 J = Idx(NX, NY, NZ);
								if (Weight[J] <= 0.0f)
								{
									continue;
								}
								const float Wij = (DX == 0 && DY == 0 && DZ == 0) ? 2.4f : 1.0f;
								Acc += Irradiance[J] * Wij;
								Wsum += Wij;
							}
						}
					}
					NextIrr[I] = Wsum > 1e-4f ? Acc / Wsum : Irradiance[I];
				}
			}
		}
		Irradiance = NextIrr;
	}

	bool Capture(
		UWorld* World,
		AActor* IgnoreActor,
		const FBox& WorldBounds,
		int32 Dim,
		TArray<FFloat16Color>& OutIrradiance,
		TArray<FFloat16Color>& OutVisibility)
	{
		OutIrradiance.Reset();
		OutVisibility.Reset();
		if (!World || !WorldBounds.IsValid || Dim < 8)
		{
			return false;
		}

		const FVector Size = WorldBounds.GetSize();
		const FVector Center = WorldBounds.GetCenter();
		if (Size.GetAbsMin() < 10.0f)
		{
			UE_LOG(LogRRFGILumenSnapshot, Warning, TEXT("RRF-GI Lumen snapshot: volume is too small."));
			return false;
		}

		const int32 CaptureSize = Dim >= 192 ? 768 : (Dim >= 96 ? 512 : 256);
		const float MaxViewCm = FMath::Max(Size.GetMax() * 1.75f, 400.0f);
		const int32 VoxelCount = Dim * Dim * Dim;
		TArray<FVector3f> AccExitant;
		TArray<FVector3f> AccAlbedo;
		TArray<float> AccWeight;
		AccExitant.SetNumZeroed(VoxelCount);
		AccAlbedo.SetNumZeroed(VoxelCount);
		AccWeight.SetNumZeroed(VoxelCount);

		FCaptureScope Scope;

		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		SpawnParams.ObjectFlags |= RF_Transient;
		ASceneCapture2D* CaptureActor = World->SpawnActor<ASceneCapture2D>(Center, FRotator::ZeroRotator, SpawnParams);
		if (!CaptureActor)
		{
			UE_LOG(LogRRFGILumenSnapshot, Error, TEXT("RRF-GI Lumen snapshot: could not spawn scene capture."));
			return false;
		}
		CaptureActor->SetActorHiddenInGame(true);
#if WITH_EDITOR
		CaptureActor->SetIsTemporarilyHiddenInEditor(true);
#endif

		USceneCaptureComponent2D* Cap = CaptureActor->GetCaptureComponent2D();
		if (!Cap)
		{
			World->DestroyActor(CaptureActor);
			return false;
		}

		UTextureRenderTarget2D* ColorRT = MakeRT(CaptureSize, PF_FloatRGBA);
		UTextureRenderTarget2D* DepthRT = MakeRT(CaptureSize, PF_FloatRGBA);
		UTextureRenderTarget2D* AlbedoRT = MakeRT(CaptureSize, PF_FloatRGBA);

		Cap->TextureTarget = ColorRT;
		Cap->CaptureSource = SCS_SceneColorHDR;
		Cap->ProjectionType = ECameraProjectionMode::Perspective;
		Cap->FOVAngle = 90.0f;
		Cap->bCaptureEveryFrame = false;
		Cap->bCaptureOnMovement = false;
		Cap->bAlwaysPersistRenderingState = true;
		Cap->bUseRayTracingIfEnabled = true;
		Cap->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_RenderScenePrimitives;
		Cap->bOverride_CustomNearClippingPlane = true;
		Cap->CustomNearClippingPlane = 2.0f;
		Cap->bAutoCalculateOrthoPlanes = false;
		Cap->MaxViewDistanceOverride = MaxViewCm;
		Cap->PostProcessBlendWeight = 1.0f;
		Cap->PostProcessSettings.bOverride_DynamicGlobalIlluminationMethod = true;
		Cap->PostProcessSettings.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::Lumen;
		Cap->PostProcessSettings.bOverride_ReflectionMethod = true;
		Cap->PostProcessSettings.ReflectionMethod = EReflectionMethod::Lumen;
		Cap->PostProcessSettings.bOverride_LumenFinalGatherScreenTraces = true;
		Cap->PostProcessSettings.LumenFinalGatherScreenTraces = true;
		Cap->PostProcessSettings.bOverride_LumenReflectionsScreenTraces = true;
		Cap->PostProcessSettings.LumenReflectionsScreenTraces = true;
		Cap->PostProcessSettings.bOverride_LumenSurfaceCacheResolution = true;
		Cap->PostProcessSettings.LumenSurfaceCacheResolution = 1.0f;
		Cap->PostProcessSettings.bOverride_LumenSceneLightingQuality = true;
		Cap->PostProcessSettings.LumenSceneLightingQuality = 2.0f;
		Cap->PostProcessSettings.bOverride_LumenFinalGatherQuality = true;
		Cap->PostProcessSettings.LumenFinalGatherQuality = 2.0f;
		Cap->PostProcessSettings.bOverride_LumenSceneLightingUpdateSpeed = true;
		Cap->PostProcessSettings.LumenSceneLightingUpdateSpeed = 4.0f;
		Cap->PostProcessSettings.bOverride_LumenFinalGatherLightingUpdateSpeed = true;
		Cap->PostProcessSettings.LumenFinalGatherLightingUpdateSpeed = 4.0f;
		Cap->PostProcessSettings.bOverride_LumenSceneViewDistance = true;
		Cap->PostProcessSettings.LumenSceneViewDistance = MaxViewCm;
		Cap->PostProcessSettings.bOverride_LumenMaxTraceDistance = true;
		Cap->PostProcessSettings.LumenMaxTraceDistance = MaxViewCm;
		Cap->PostProcessSettings.bOverride_LumenDiffuseColorBoost = true;
		Cap->PostProcessSettings.LumenDiffuseColorBoost = 2.0f;
		if (IgnoreActor)
		{
			Cap->HiddenActors.AddUnique(IgnoreActor);
		}
		for (TObjectIterator<ARRFGIVolume> It; It; ++It)
		{
			ARRFGIVolume* Volume = *It;
			if (Volume && Volume->GetWorld() == World)
			{
				Cap->HiddenActors.AddUnique(Volume);
			}
		}

		FEngineShowFlags& Flags = Cap->ShowFlags;
		Flags = FEngineShowFlags(ESFIM_Game);
		Flags.SetLumenGlobalIllumination(true);
		Flags.SetLumenReflections(true);
		Flags.SetGlobalIllumination(true);
		Flags.SetLighting(true);
		Flags.SetPostProcessing(true);
		Flags.SetBloom(false);
		Flags.SetEyeAdaptation(false);
		Flags.SetTemporalAA(true);
		Flags.SetFog(true);
		Flags.SetAtmosphere(true);
		Flags.SetCloud(false);
		Flags.SetParticles(false);
		Flags.SetVolumes(false);
		Flags.SetCollision(false);
		Flags.SetHitProxies(false);
		Flags.SetStaticMeshes(true);
		Flags.SetInstancedStaticMeshes(true);
		Flags.SetNaniteMeshes(true);
		Flags.SetLandscape(true);
		Flags.SetSkeletalMeshes(true);
		Flags.SetTranslucency(true);
		Flags.SetSkyLighting(true);

		const FRotator FaceRot[6] = {
			FRotator(0, 0, 0),
			FRotator(0, 180, 0),
			FRotator(0, 90, 0),
			FRotator(0, -90, 0),
			FRotator(-90, 0, 0),
			FRotator(90, 0, 0)
		};

		TArray<FVector> Probes;
		Probes.Add(Center);
		for (int32 Z = 0; Z < 2; ++Z)
		{
			for (int32 Y = 0; Y < 2; ++Y)
			{
				for (int32 X = 0; X < 2; ++X)
				{
					Probes.Add(WorldBounds.Min + Size * FVector(
						0.28f + static_cast<float>(X) * 0.44f,
						0.28f + static_cast<float>(Y) * 0.44f,
						0.28f + static_cast<float>(Z) * 0.44f));
				}
			}
		}

		const int32 FaceCount = Probes.Num() * 6;
		FScopedSlowTask Slow(
			static_cast<float>(FaceCount + 3),
			NSLOCTEXT("RRFGI", "LumenSnapshot", "RRF-GI Lumen snapshot"));
		Slow.MakeDialog(true);

		int32 Splats = 0;
		bool bCancelled = false;
		for (int32 Probe = 0; Probe < Probes.Num() && !bCancelled; ++Probe)
		{
			const FVector ProbePos = Probes[Probe];
			for (int32 Axis = 0; Axis < 6; ++Axis)
			{
				Slow.EnterProgressFrame(1.0f, FText::FromString(FString::Printf(
					TEXT("Lumen probe %d/%d face %d"), Probe + 1, Probes.Num(), Axis + 1)));
				if (Slow.ShouldCancel())
				{
					bCancelled = true;
					break;
				}

				CaptureActor->SetActorLocationAndRotation(ProbePos, FaceRot[Axis]);
				const FRotationMatrix Rot(FaceRot[Axis]);
				const FVector Forward = Rot.GetUnitAxis(EAxis::X);
				const FVector Right = Rot.GetUnitAxis(EAxis::Y);
				const FVector Up = Rot.GetUnitAxis(EAxis::Z);

				Cap->TextureTarget = ColorRT;
				Cap->CaptureSource = SCS_SceneColorHDR;
				const int32 Warmup = (Probe == 0 && Axis == 0) ? 12 : 5;
				for (int32 Warm = 0; Warm < Warmup; ++Warm)
				{
					Cap->CaptureScene();
				}

				TArray<FLinearColor> Colors;
				if (!ReadRT(ColorRT, Colors))
				{
					UE_LOG(LogRRFGILumenSnapshot, Warning, TEXT("RRF-GI Lumen snapshot: color readback failed."));
					continue;
				}

				Cap->TextureTarget = DepthRT;
				Cap->CaptureSource = SCS_SceneDepth;
				Cap->CaptureScene();
				TArray<FLinearColor> Depths;
				if (!ReadRT(DepthRT, Depths))
				{
					continue;
				}

				Cap->TextureTarget = AlbedoRT;
				Cap->CaptureSource = SCS_BaseColor;
				Cap->CaptureScene();
				TArray<FLinearColor> Albedos;
				if (!ReadRT(AlbedoRT, Albedos) || Albedos.Num() != Colors.Num())
				{
					Albedos.SetNum(Colors.Num());
					for (FLinearColor& A : Albedos)
					{
						A = FLinearColor(0.4f, 0.4f, 0.4f);
					}
				}

				for (int32 Y = 0; Y < CaptureSize; ++Y)
				{
					for (int32 X = 0; X < CaptureSize; ++X)
					{
						const int32 P = Y * CaptureSize + X;
						const float DepthCm = DepthToCm(Depths[P].R, MaxViewCm);
						if (DepthCm < 0.0f)
						{
							continue;
						}

						const float NdcX = ((static_cast<float>(X) + 0.5f) / static_cast<float>(CaptureSize)) * 2.0f - 1.0f;
						const float NdcY = 1.0f - ((static_cast<float>(Y) + 0.5f) / static_cast<float>(CaptureSize)) * 2.0f;
						const FVector WorldPos = ProbePos
							+ Right * (NdcX * DepthCm)
							+ Up * (NdcY * DepthCm)
							+ Forward * DepthCm;

						if (!WorldBounds.IsInsideOrOn(WorldPos))
						{
							continue;
						}

						const FVector VoxelF = (WorldPos - WorldBounds.Min) / Size * FVector(Dim, Dim, Dim);
						if (VoxelF.X < -0.5 || VoxelF.Y < -0.5 || VoxelF.Z < -0.5
							|| VoxelF.X > Dim + 0.5 || VoxelF.Y > Dim + 0.5 || VoxelF.Z > Dim + 0.5)
						{
							continue;
						}

						FLinearColor Scene = Colors[P];
						if (!FMath::IsFinite(Scene.R) || !FMath::IsFinite(Scene.G) || !FMath::IsFinite(Scene.B))
						{
							continue;
						}
						const FVector3f Lit(
							FMath::Clamp(Scene.R, 0.0f, 16.0f),
							FMath::Clamp(Scene.G, 0.0f, 16.0f),
							FMath::Clamp(Scene.B, 0.0f, 16.0f));
						FLinearColor AlbC = Albedos[P];
						FVector3f Alb(
							FMath::Clamp(AlbC.R, 0.0f, 1.0f),
							FMath::Clamp(AlbC.G, 0.0f, 1.0f),
							FMath::Clamp(AlbC.B, 0.0f, 1.0f));
						if (Alb.GetMax() < 0.02f)
						{
							Alb = FVector3f(0.4f, 0.4f, 0.4f);
						}
						SplatTrilinear(AccExitant, AccAlbedo, AccWeight, Dim, VoxelF, Lit, Alb);
						++Splats;
					}
				}
			}
		}

		World->DestroyActor(CaptureActor);

		TArray<FVector3f> Irradiance;
		TArray<FVector3f> Albedo;
		Irradiance.SetNumZeroed(VoxelCount);
		Albedo.SetNumZeroed(VoxelCount);
		int32 SurfaceVoxels = 0;
		for (int32 I = 0; I < VoxelCount; ++I)
		{
			if (AccWeight[I] <= 0.0f)
			{
				continue;
			}
			const FVector3f Exitant = AccExitant[I] / AccWeight[I];
			FVector3f SurfAlbedo = AccAlbedo[I] / AccWeight[I];
			if (SurfAlbedo.GetMax() < 0.02f)
			{
				SurfAlbedo = FVector3f(0.4f, 0.4f, 0.4f);
			}
			Albedo[I] = SurfAlbedo;
			Irradiance[I] = FVector3f(
				Exitant.X / FMath::Max(SurfAlbedo.X, 0.06f),
				Exitant.Y / FMath::Max(SurfAlbedo.Y, 0.06f),
				Exitant.Z / FMath::Max(SurfAlbedo.Z, 0.06f));
			AccWeight[I] = 1.0f;
			++SurfaceVoxels;
		}

		UE_LOG(LogRRFGILumenSnapshot, Display,
			TEXT("RRF-GI Lumen snapshot: %d surface voxels from %d splats (%d^3, %d probes). Running 4 colored bounces."),
			SurfaceVoxels, Splats, Dim, Probes.Num());

		if (SurfaceVoxels < 8)
		{
			UE_LOG(LogRRFGILumenSnapshot, Warning,
				TEXT("RRF-GI Lumen snapshot captured almost no surfaces. Enable Lumen (High/Epic GI) and recapture."));
			return false;
		}

		Slow.EnterProgressFrame(1.0f, NSLOCTEXT("RRFGI", "LumenBounces", "Colored multi-bounce"));
		BounceColored(Irradiance, Albedo, AccWeight, Dim);
		Slow.EnterProgressFrame(1.0f, NSLOCTEXT("RRFGI", "LumenDensify", "Fill and smooth voxels"));
		DensifyAndSmooth(Irradiance, AccWeight, Dim, Slow);
		Slow.EnterProgressFrame(1.0f);

		OutIrradiance.SetNumUninitialized(VoxelCount);
		OutVisibility.SetNumUninitialized(VoxelCount);
		for (int32 I = 0; I < VoxelCount; ++I)
		{
			const float W = AccWeight[I];
			const FVector3f C = Irradiance[I];
			OutIrradiance[I] = FFloat16Color(FLinearColor(C.X, C.Y, C.Z, W > 0.0f ? 1.0f : 0.0f));
			const float Vis = W > 0.0f ? 1.0f : 0.0f;
			OutVisibility[I] = FFloat16Color(FLinearColor(Vis, Vis, Vis, Vis));
		}
		return true;
	}
}
