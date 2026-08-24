// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIGpuBake.h"
#include "RRFGIShaders.h"
#include "RRFGIVolume.h"
#include "RRFGIRegionVolume.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "Engine/StaticMesh.h"
#include "Components/StaticMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "StaticMeshResources.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderGraphResources.h"
#include "GlobalShader.h"
#include "RHICommandList.h"
#include "RHIGlobals.h"
#include "RHI.h"
#include "RenderingThread.h"
#include "RendererInterface.h"
#include "RenderTargetPool.h"
#include "Containers/StaticArray.h"
#include "RHIGPUReadback.h"
#include "Math/Float16.h"
#include "UObject/UObjectIterator.h"
#include "Templates/Function.h"
#include "LandscapeComponent.h"
#include "LandscapeHeightfieldCollisionComponent.h"
#include "LandscapeDataAccess.h"
#include "HAL/PlatformAtomics.h"
#include "Misc/ScopedSlowTask.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "RHIStaticStates.h"
#include "Misc/Compression.h"
#include "Math/Float16Color.h"

DEFINE_LOG_CATEGORY_STATIC(LogRRFGIGpuBake, Log, All);

namespace
{
	int32 GpuSampleCount(const FRRFGIBakeSettings& Settings)
	{
		int32 Count = 16;
		if (Settings.MonteCarloSamples >= 8)
		{
			Count = FMath::Clamp(Settings.MonteCarloSamples, 8, 64);
		}
		else
		{
			switch (Settings.Quality)
			{
			case ERRFGIBakeQuality::Fast: Count = 16; break;
			case ERRFGIBakeQuality::Quality: Count = 24; break;
			case ERRFGIBakeQuality::Ultra: Count = 32; break;
			default: Count = 16; break;
			}
		}
		if (Settings.Resolution >= 256)
		{
			Count = FMath::Max(Count, 24);
		}
		if (Settings.Resolution >= 1024)
		{
			Count = FMath::Max(Count, 32);
		}
		return Count;
	}

	void AddVolumeFilterPasses(
		FRDGBuilder& GraphBuilder,
		FRDGTextureRef IrradianceRDG,
		FRDGTextureRef VisibilityRDG,
		int32 Dim,
		int32 DilatePasses,
		int32 BlurPasses)
	{
		const FRDGTextureDesc VolDesc = FRDGTextureDesc::Create3D(
			FIntVector(Dim, Dim, Dim),
			PF_FloatRGBA,
			FClearValueBinding::Black,
			TexCreate_ShaderResource | TexCreate_UAV);
		FRDGTextureRef TempIrr = GraphBuilder.CreateTexture(VolDesc, TEXT("RRFGI.FilterIrr"));
		FRDGTextureRef TempVis = GraphBuilder.CreateTexture(VolDesc, TEXT("RRFGI.FilterVis"));
		const FIntVector GroupCount(
			FMath::DivideAndRoundUp(Dim, 4),
			FMath::DivideAndRoundUp(Dim, 4),
			FMath::DivideAndRoundUp(Dim, 4));
		TShaderMapRef<FRRFGIGpuBlurCS> BlurShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
		if (!BlurShader.IsValid())
		{
			return;
		}

		auto Run = [&](uint32 bFillEmpty)
		{
			AddCopyTexturePass(GraphBuilder, IrradianceRDG, TempIrr);
			AddCopyTexturePass(GraphBuilder, VisibilityRDG, TempVis);
			FRRFGIGpuBlurCS::FParameters* BlurParams = GraphBuilder.AllocParameters<FRRFGIGpuBlurCS::FParameters>();
			BlurParams->InIrradiance = TempIrr;
			BlurParams->InVisibility = TempVis;
			BlurParams->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
			BlurParams->OutIrradiance = GraphBuilder.CreateUAV(IrradianceRDG);
			BlurParams->OutVisibility = GraphBuilder.CreateUAV(VisibilityRDG);
			BlurParams->VolumeDim = FIntVector(Dim, Dim, Dim);
			BlurParams->bFillEmpty = bFillEmpty;
			FComputeShaderUtils::AddPass(
				GraphBuilder,
				bFillEmpty ? RDG_EVENT_NAME("RRFGI.GpuDilate") : RDG_EVENT_NAME("RRFGI.GpuBlur"),
				BlurShader,
				BlurParams,
				GroupCount);
		};

		for (int32 i = 0; i < DilatePasses; ++i)
		{
			Run(1u);
		}
		for (int32 i = 0; i < BlurPasses; ++i)
		{
			Run(0u);
		}
	}

	void AppendTriangle(
		TArray<FVector4f>& Vertices,
		const FVector& A,
		const FVector& B,
		const FVector& C,
		const FBox& WorldBounds,
		int32 MaxVertices)
	{
		if (Vertices.Num() + 3 > MaxVertices)
		{
			return;
		}

		FBox TriBounds(ForceInit);
		TriBounds += A;
		TriBounds += B;
		TriBounds += C;
		if (!TriBounds.Intersect(WorldBounds))
		{
			return;
		}

		Vertices.Add(FVector4f(FVector3f(A), 1.0f));
		Vertices.Add(FVector4f(FVector3f(B), 1.0f));
		Vertices.Add(FVector4f(FVector3f(C), 1.0f));
	}

	int32 PickOccupancyLOD(const UStaticMesh* Mesh)
	{
		if (!Mesh || !Mesh->GetRenderData() || Mesh->GetRenderData()->LODResources.Num() == 0)
		{
			return INDEX_NONE;
		}

		const FStaticMeshRenderData* RenderData = Mesh->GetRenderData();
		int32 Fallback = INDEX_NONE;
		for (int32 LodIndex = RenderData->LODResources.Num() - 1; LodIndex >= 0; --LodIndex)
		{
			const FStaticMeshLODResources& LOD = RenderData->LODResources[LodIndex];
			const int32 VertCount = static_cast<int32>(LOD.VertexBuffers.PositionVertexBuffer.GetNumVertices());
			const int32 IndexCount = LOD.IndexBuffer.GetNumIndices();
			if (VertCount < 3 || IndexCount < 3)
			{
				continue;
			}
			Fallback = LodIndex;
			// Skip stub LODs that drop table legs / TV stands.
			if (IndexCount / 3 >= 32)
			{
				return LodIndex;
			}
		}
		return Fallback;
	}

	void AppendFromRenderLOD(
		TArray<FVector4f>& Vertices,
		const UStaticMesh* Mesh,
		const FTransform& Transform,
		const FBox& WorldBounds,
		int32 MaxVertices,
		int32 LodIndex,
		int32 TriangleStride)
	{
		if (!Mesh || !Mesh->GetRenderData() || !Mesh->GetRenderData()->LODResources.IsValidIndex(LodIndex))
		{
			return;
		}

		const FStaticMeshLODResources& LOD = Mesh->GetRenderData()->LODResources[LodIndex];
		const FPositionVertexBuffer& Positions = LOD.VertexBuffers.PositionVertexBuffer;
		const int32 VertCount = static_cast<int32>(Positions.GetNumVertices());
		if (VertCount < 3 || LOD.IndexBuffer.GetNumIndices() < 3)
		{
			return;
		}

		const FIndexArrayView Indices = LOD.IndexBuffer.GetArrayView();
		const int32 IndexCount = Indices.Num();
		if (IndexCount < 3)
		{
			return;
		}

		const int32 Stride = FMath::Max(TriangleStride, 1) * 3;
		for (int32 I = 0; I + 2 < IndexCount && Vertices.Num() + 3 <= MaxVertices; I += Stride)
		{
			const int32 IA = static_cast<int32>(Indices[I]);
			const int32 IB = static_cast<int32>(Indices[I + 1]);
			const int32 IC = static_cast<int32>(Indices[I + 2]);
			if (IA < 0 || IB < 0 || IC < 0 || IA >= VertCount || IB >= VertCount || IC >= VertCount)
			{
				continue;
			}

			const FVector A = Transform.TransformPosition(FVector(Positions.VertexPosition(IA)));
			const FVector B = Transform.TransformPosition(FVector(Positions.VertexPosition(IB)));
			const FVector C = Transform.TransformPosition(FVector(Positions.VertexPosition(IC)));
			AppendTriangle(Vertices, A, B, C, WorldBounds, MaxVertices);
		}
	}

	void AppendBoundsBox(
		TArray<FVector4f>& Vertices,
		const FBox& MeshBox,
		const FBox& WorldBounds,
		int32 MaxVertices)
	{
		if (!MeshBox.Intersect(WorldBounds) || Vertices.Num() + 36 > MaxVertices)
		{
			return;
		}

		const FVector Min = MeshBox.Min;
		const FVector Max = MeshBox.Max;
		const FVector Corners[8] = {
			FVector(Min.X, Min.Y, Min.Z), FVector(Max.X, Min.Y, Min.Z),
			FVector(Max.X, Max.Y, Min.Z), FVector(Min.X, Max.Y, Min.Z),
			FVector(Min.X, Min.Y, Max.Z), FVector(Max.X, Min.Y, Max.Z),
			FVector(Max.X, Max.Y, Max.Z), FVector(Min.X, Max.Y, Max.Z)
		};
		const int32 Faces[12][3] = {
			{0, 1, 2}, {0, 2, 3}, {4, 6, 5}, {4, 7, 6},
			{0, 4, 5}, {0, 5, 1}, {3, 2, 6}, {3, 6, 7},
			{0, 3, 7}, {0, 7, 4}, {1, 5, 6}, {1, 6, 2}
		};
		for (int32 T = 0; T < 12; ++T)
		{
			AppendTriangle(
				Vertices,
				Corners[Faces[T][0]],
				Corners[Faces[T][1]],
				Corners[Faces[T][2]],
				WorldBounds,
				MaxVertices);
		}
	}

	void AppendTransformedMesh(
		TArray<FVector4f>& Vertices,
		const UStaticMesh* Mesh,
		const FTransform& Transform,
		const FBox& WorldBounds,
		int32 MaxVertices)
	{
		if (!Mesh)
		{
			return;
		}

		const FBoxSphereBounds MeshBounds = Mesh->GetBounds();
		const FBox WorldMeshBox = MeshBounds.GetBox().TransformBy(Transform);
		if (!WorldMeshBox.Intersect(WorldBounds))
		{
			return;
		}

		const int32 LodIndex = PickOccupancyLOD(Mesh);
		const int32 CountBefore = Vertices.Num();
		if (LodIndex != INDEX_NONE)
		{
			const FStaticMeshLODResources& LOD = Mesh->GetRenderData()->LODResources[LodIndex];
			const int32 TriangleCount = FMath::Max(LOD.IndexBuffer.GetNumIndices() / 3, 1);
			const float MeshCm = static_cast<float>(WorldMeshBox.GetSize().GetMax());
			const float VolumeCm = static_cast<float>(WorldBounds.GetSize().GetMax());
			const int32 Budget = FMath::Clamp(
				FMath::RoundToInt((MeshCm / FMath::Max(VolumeCm, 1.0f)) * 120000.0f),
				200,
				16000);
			const int32 Stride = FMath::Max(1, TriangleCount / Budget);
			AppendFromRenderLOD(Vertices, Mesh, Transform, WorldBounds, MaxVertices, LodIndex, Stride);
		}
		if (Vertices.Num() == CountBefore)
		{
			const float MeshCm = static_cast<float>(WorldMeshBox.GetSize().GetMax());
			if (MeshCm <= 100.0f)
			{
				AppendBoundsBox(Vertices, WorldMeshBox, WorldBounds, MaxVertices);
			}
		}
	}

	int32 LandscapeStep(float VoxelCm, float QuadCm, int32 Quads)
	{
		return FMath::Clamp(FMath::RoundToInt(VoxelCm / FMath::Max(QuadCm, 1.0f)), 1, FMath::Max(Quads, 1));
	}

	void AppendHeightGrid(
		TArray<FVector4f>& Vertices,
		const TFunctionRef<FVector(int32, int32)>& GetWorldVertex,
		int32 Quads,
		int32 Step,
		const FBox& WorldBounds,
		int32 MaxVertices,
		int32& OutTriangleCount)
	{
		for (int32 Y = 0; Y < Quads && Vertices.Num() + 6 <= MaxVertices; Y += Step)
		{
			const int32 Y1 = FMath::Min(Y + Step, Quads);
			for (int32 X = 0; X < Quads && Vertices.Num() + 6 <= MaxVertices; X += Step)
			{
				const int32 X1 = FMath::Min(X + Step, Quads);
				const int32 Before = Vertices.Num();
				const FVector A = GetWorldVertex(X, Y);
				const FVector B = GetWorldVertex(X1, Y);
				const FVector C = GetWorldVertex(X, Y1);
				const FVector D = GetWorldVertex(X1, Y1);
				AppendTriangle(Vertices, A, B, D, WorldBounds, MaxVertices);
				AppendTriangle(Vertices, A, D, C, WorldBounds, MaxVertices);
				OutTriangleCount += (Vertices.Num() - Before) / 3;
			}
		}
	}

	void AppendLandscapeCollision(
		TArray<FVector4f>& Vertices,
		UWorld* World,
		const FBox& WorldBounds,
		float VoxelCm,
		int32 MaxVertices,
		int32& OutTriangleCount)
	{
		for (TObjectIterator<ULandscapeHeightfieldCollisionComponent> It; It; ++It)
		{
			ULandscapeHeightfieldCollisionComponent* Collision = *It;
			if (!Collision || !Collision->IsRegistered() || Collision->GetWorld() != World)
			{
				continue;
			}
			if (!Collision->Bounds.GetBox().Intersect(WorldBounds))
			{
				continue;
			}

			const int32 Quads = Collision->CollisionSizeQuads;
			if (Quads < 1)
			{
				continue;
			}

			const FTransform WorldTM = Collision->GetComponentTransform();
			const float CollisionScale = FMath::Max(Collision->CollisionScale, KINDA_SMALL_NUMBER);
			const FVector V00 = WorldTM.TransformPosition(FVector(0.0, 0.0, 0.0));
			const FVector V10 = WorldTM.TransformPosition(FVector(CollisionScale, 0.0, 0.0));
			const float QuadCm = FMath::Max(static_cast<float>((V10 - V00).Size()), 1.0f);
			const int32 Step = LandscapeStep(VoxelCm, QuadCm, Quads);

			AppendHeightGrid(Vertices,
				[&WorldTM, Collision, CollisionScale](int32 X, int32 Y)
				{
					const TOptional<float> Height = Collision->GetHeight(
						static_cast<float>(X),
						static_cast<float>(Y),
						EHeightfieldSource::Complex);
					const float LocalZ = Height.IsSet() ? Height.GetValue() * LANDSCAPE_ZSCALE : 0.0f;
					return WorldTM.TransformPosition(FVector(
						static_cast<double>(X) * CollisionScale,
						static_cast<double>(Y) * CollisionScale,
						static_cast<double>(LocalZ)));
				},
				Quads, Step, WorldBounds, MaxVertices, OutTriangleCount);
		}
	}

	void AppendLandscape(
		TArray<FVector4f>& Vertices,
		UWorld* World,
		const FBox& WorldBounds,
		int32 OccupancyDim,
		int32 MaxVertices)
	{
		if (!World || OccupancyDim < 2)
		{
			return;
		}

		const FVector Extent = WorldBounds.GetSize();
		const float VoxelCm = FMath::Min3(
			static_cast<float>(Extent.X),
			static_cast<float>(Extent.Y),
			static_cast<float>(Extent.Z)) / static_cast<float>(OccupancyDim);

		int32 LandscapeTris = 0;
#if WITH_EDITOR
		for (TObjectIterator<ULandscapeComponent> It; It; ++It)
		{
			ULandscapeComponent* Component = *It;
			if (!Component || !Component->IsRegistered() || Component->GetWorld() != World || !Component->IsVisible())
			{
				continue;
			}
			if (!Component->Bounds.GetBox().Intersect(WorldBounds))
			{
				continue;
			}
			if (!Component->GetHeightmap(false))
			{
				continue;
			}

			const int32 Quads = Component->ComponentSizeQuads;
			if (Quads < 1)
			{
				continue;
			}

			FLandscapeComponentDataInterface Data(Component, 0, false);
			if (!Data.GetRawHeightData())
			{
				continue;
			}

			const FVector V00 = Data.GetWorldVertex(0, 0);
			const FVector V10 = Data.GetWorldVertex(FMath::Min(1, Quads), 0);
			const float QuadCm = FMath::Max(static_cast<float>((V10 - V00).Size()), 1.0f);
			const int32 Step = LandscapeStep(VoxelCm, QuadCm, Quads);

			AppendHeightGrid(Vertices,
				[&Data](int32 X, int32 Y)
				{
					return Data.GetWorldVertex(X, Y);
				},
				Quads, Step, WorldBounds, MaxVertices, LandscapeTris);
		}
#endif

		if (LandscapeTris == 0)
		{
			AppendLandscapeCollision(Vertices, World, WorldBounds, VoxelCm, MaxVertices, LandscapeTris);
		}

		UE_LOG(LogRRFGIGpuBake, Display, TEXT("RRF-GI GPU bake: landscape contributed %d triangles."), LandscapeTris);
	}
}

bool RRFGIRunGpuBake(
	UWorld* World,
	AActor* IgnoreActor,
	const FBox& WorldBounds,
	const FRRFGIBakeSettings& Settings,
	const FRRFGIPackedLight* Lights,
	int32 LightCount,
	const FLinearColor& SkyColor,
	FTextureRHIRef& OutIrradianceRHI,
	FTextureRHIRef& OutVisibilityRHI,
	const FVector3f& BounceStrength,
	const TArray<FBox>& BlockBoxes)
{
	if (!World || !Lights)
	{
		return false;
	}

	const int32 RequestedDim = RRFGIRequestedBakeDim(Settings.Resolution);
	const FVector VolumeSizeCm = WorldBounds.GetSize();
	const int32 Dim = RRFGIGpuVolumeDimForWorldBox(RequestedDim, VolumeSizeCm);
	const int32 OccDim = FMath::Clamp(Dim * 2, Dim, RRFGI_MAX_OCCUPANCY_DIM);
	{
		const float CellX = static_cast<float>(VolumeSizeCm.X) / FMath::Max(Dim, 1);
		const float CellY = static_cast<float>(VolumeSizeCm.Y) / FMath::Max(Dim, 1);
		const float CellZ = static_cast<float>(VolumeSizeCm.Z) / FMath::Max(Dim, 1);
		UE_LOG(LogRRFGIGpuBake, Display,
			TEXT("RRF-GI bake grid %d^3 over %.0fx%.0fx%.0f cm (cells %.0f x %.0f x %.0f cm)."),
			Dim, VolumeSizeCm.X, VolumeSizeCm.Y, VolumeSizeCm.Z, CellX, CellY, CellZ);
		if (RequestedDim != Dim)
		{
			UE_LOG(LogRRFGIGpuBake, Display,
				TEXT("RRF-GI bake resolution %d using %d^3 so Store GI stays under 100 MB."),
				Settings.Resolution, Dim);
		}
	}
	int32 SampleCount = GpuSampleCount(Settings);
	if (Dim >= 192)
	{
		SampleCount = FMath::Min(SampleCount, 12);
	}
	else if (Dim >= 128)
	{
		SampleCount = FMath::Min(SampleCount, 16);
	}
	const int32 BounceIters = Dim >= 128 ? 1 : 2;
	const int32 PropIters = Dim >= 128 ? 2 : 4;
	const int32 MaxVertices = 120000 * 3;

	FScopedSlowTask Slow(4.0f, NSLOCTEXT("RRFGI", "GpuBake", "RRF-GI GPU bake"));
	Slow.MakeDialog(true);
	Slow.EnterProgressFrame(1.0f, NSLOCTEXT("RRFGI", "GpuBakeGather", "Gathering occupancy meshes..."));

	TArray<FVector4f> Vertices;
	Vertices.Reserve(FMath::Min(MaxVertices, 120000));

	int32 VisitedActors = 0;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* Actor = *It;
		if (!Actor || Actor == IgnoreActor)
		{
			continue;
		}
		if (Actor->IsA<ARRFGIVolume>() || Actor->IsA<ARRFGIRegionVolume>())
		{
			continue;
		}

		++VisitedActors;
		if ((VisitedActors & 7) == 0)
		{
			Slow.EnterProgressFrame(0.0f);
			if (Slow.ShouldCancel())
			{
				UE_LOG(LogRRFGIGpuBake, Warning, TEXT("RRF-GI GPU bake cancelled while gathering meshes."));
				return false;
			}
		}

		const FBox ActorBox = Actor->GetComponentsBoundingBox(true);
		if (!ActorBox.Intersect(WorldBounds))
		{
			continue;
		}

		TInlineComponentArray<UStaticMeshComponent*> MeshComponents;
		Actor->GetComponents(MeshComponents);
		for (UStaticMeshComponent* Component : MeshComponents)
		{
			if (!Component || !Component->IsRegistered() || !Component->IsVisible())
			{
				continue;
			}
			if (Vertices.Num() >= MaxVertices)
			{
				break;
			}
			if (!Component->Bounds.GetBox().Intersect(WorldBounds))
			{
				continue;
			}

			if (const UInstancedStaticMeshComponent* ISM = Cast<UInstancedStaticMeshComponent>(Component))
			{
				const int32 InstanceCount = ISM->GetInstanceCount();
				const int32 MaxInstances = 64;
				const int32 InstanceStride = FMath::Max(1, InstanceCount / MaxInstances);
				for (int32 InstanceIndex = 0; InstanceIndex < InstanceCount && Vertices.Num() < MaxVertices; InstanceIndex += InstanceStride)
				{
					FTransform InstanceTransform;
					ISM->GetInstanceTransform(InstanceIndex, InstanceTransform, true);
					AppendTransformedMesh(Vertices, ISM->GetStaticMesh(), InstanceTransform, WorldBounds, MaxVertices);
				}
			}
			else
			{
				AppendTransformedMesh(Vertices, Component->GetStaticMesh(), Component->GetComponentTransform(), WorldBounds, MaxVertices);
			}
		}
		if (Vertices.Num() >= MaxVertices)
		{
			break;
		}
	}

	AppendLandscape(Vertices, World, WorldBounds, OccDim, MaxVertices);

	if (BlockBoxes.Num() > 0)
	{
		auto PointInBlocks = [&BlockBoxes](const FVector4f& P)
		{
			const FVector WorldP(P.X, P.Y, P.Z);
			for (const FBox& Box : BlockBoxes)
			{
				if (Box.IsInsideOrOn(WorldP))
				{
					return true;
				}
			}
			return false;
		};

		TArray<FVector4f> Kept;
		Kept.Reserve(Vertices.Num());
		for (int32 i = 0; i + 2 < Vertices.Num(); i += 3)
		{
			if (PointInBlocks(Vertices[i]) && PointInBlocks(Vertices[i + 1]) && PointInBlocks(Vertices[i + 2]))
			{
				continue;
			}
			Kept.Add(Vertices[i]);
			Kept.Add(Vertices[i + 1]);
			Kept.Add(Vertices[i + 2]);
		}
		Vertices = MoveTemp(Kept);
	}

	const uint32 TriangleCount = static_cast<uint32>(Vertices.Num() / 3);
	if (Vertices.Num() >= MaxVertices)
	{
		UE_LOG(LogRRFGIGpuBake, Warning,
			TEXT("RRF-GI GPU bake capped occupancy at %u triangles so the editor stays responsive."),
			TriangleCount);
	}
	UE_LOG(LogRRFGIGpuBake, Display, TEXT("RRF-GI GPU bake: %u triangles, occupancy %d^3, GI %d^3, %d rays."),
		TriangleCount, OccDim, Dim, SampleCount);

	if (TriangleCount == 0)
	{
		UE_LOG(LogRRFGIGpuBake, Warning, TEXT("RRF-GI GPU bake: no static mesh or landscape triangles in the volume."));
		return false;
	}

	struct FResult
	{
		FTextureRHIRef IrradianceRHI;
		FTextureRHIRef VisibilityRHI;
		bool bSuccess = false;
	};

	TSharedRef<FResult> Result = MakeShared<FResult>();
	FEvent* Done = FPlatformProcess::GetSynchEventFromPool(true);

	TArray<FVector4f> VerticesCopy = MoveTemp(Vertices);
	TStaticArray<FRRFGIPackedLight, 16> Packed;
	const int32 PackedCount = FMath::Clamp(LightCount, 0, 16);
	for (int32 i = 0; i < 16; ++i)
	{
		Packed[i] = (i < PackedCount) ? Lights[i] : FRRFGIPackedLight();
	}
	TStaticArray<FVector4f, RRFGI_MAX_BLOCK_VOLUMES> PackedBlockMin;
	TStaticArray<FVector4f, RRFGI_MAX_BLOCK_VOLUMES> PackedBlockMax;
	const int32 PackedBlockCount = FMath::Clamp(BlockBoxes.Num(), 0, RRFGI_MAX_BLOCK_VOLUMES);
	for (int32 i = 0; i < RRFGI_MAX_BLOCK_VOLUMES; ++i)
	{
		if (i < PackedBlockCount)
		{
			PackedBlockMin[i] = FVector4f(FVector3f(BlockBoxes[i].Min), 0.0f);
			PackedBlockMax[i] = FVector4f(FVector3f(BlockBoxes[i].Max), 0.0f);
		}
		else
		{
			PackedBlockMin[i] = FVector4f::Zero();
			PackedBlockMax[i] = FVector4f::Zero();
		}
	}
	const FVector3f VolumeMin(WorldBounds.Min);
	const FVector3f VolumeSize(WorldBounds.Max - WorldBounds.Min);
	const FVector3f Sky(SkyColor.R, SkyColor.G, SkyColor.B);

	Slow.EnterProgressFrame(1.0f, NSLOCTEXT("RRFGI", "GpuBakeDispatch", "Dispatching GPU voxelize + bounce..."));
	{
		const TShaderMapRef<FRRFGIVoxelizeCS> VoxelizeCS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
		const TShaderMapRef<FRRFGIOccupancyMaskCS> MaskCS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
		const TShaderMapRef<FRRFGIGpuBakeCS> BakeCS(GetGlobalShaderMap(GMaxRHIFeatureLevel));
		if (!VoxelizeCS.IsValid() || !BakeCS.IsValid())
		{
			UE_LOG(LogRRFGIGpuBake, Error, TEXT("RRF-GI GPU bake shaders are not ready."));
			return false;
		}
		(void)MaskCS;
	}
	ENQUEUE_RENDER_COMMAND(RRFGIGpuBake)(
		[Result, Done, VerticesCopy = MoveTemp(VerticesCopy), Packed, PackedCount, PackedBlockMin, PackedBlockMax, PackedBlockCount, VolumeMin, VolumeSize, Sky, Dim, OccDim, SampleCount, BounceIters, PropIters, Settings, TriangleCount, BounceStrength]
		(FRHICommandListImmediate& RHICmdList) mutable
		{
			FRDGBuilder GraphBuilder(RHICmdList);

			FRDGBufferRef TriangleBuffer = CreateStructuredBuffer(
				GraphBuilder,
				TEXT("RRFGI.Triangles"),
				VerticesCopy,
				ERDGInitialDataFlags::None);

			const int32 OccCount = OccDim * OccDim * OccDim;
			FRDGBufferDesc OccupancyDesc = FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), OccCount);
			FRDGBufferRef OccupancyBuffer = GraphBuilder.CreateBuffer(OccupancyDesc, TEXT("RRFGI.Occupancy"));
			FRDGBufferUAVRef OccupancyUAV = GraphBuilder.CreateUAV(FRDGBufferUAVDesc(OccupancyBuffer, PF_R32_UINT));
			AddClearUAVPass(GraphBuilder, OccupancyUAV, 0u);

			{
				FRRFGIVoxelizeCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIVoxelizeCS::FParameters>();
				Parameters->Triangles = GraphBuilder.CreateSRV(FRDGBufferSRVDesc(TriangleBuffer));
				Parameters->Occupancy = OccupancyUAV;
				Parameters->VolumeWorldMin = VolumeMin;
				Parameters->VolumeWorldSize = FVector3f(FMath::Max(VolumeSize.X, 1.0f), FMath::Max(VolumeSize.Y, 1.0f), FMath::Max(VolumeSize.Z, 1.0f));
				Parameters->OccupancyDim = FIntVector(OccDim, OccDim, OccDim);
				Parameters->TriangleCount = TriangleCount;
				TShaderMapRef<FRRFGIVoxelizeCS> ComputeShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
				FComputeShaderUtils::AddPass(
					GraphBuilder,
					RDG_EVENT_NAME("RRFGI.Voxelize"),
					ComputeShader,
					Parameters,
					FComputeShaderUtils::GetGroupCount(static_cast<int32>(TriangleCount), 64));
			}

			if (PackedBlockCount > 0)
			{
				FRRFGIOccupancyMaskCS::FParameters* MaskParams = GraphBuilder.AllocParameters<FRRFGIOccupancyMaskCS::FParameters>();
				MaskParams->Occupancy = OccupancyUAV;
				MaskParams->VolumeWorldMin = VolumeMin;
				MaskParams->VolumeWorldSize = FVector3f(FMath::Max(VolumeSize.X, 1.0f), FMath::Max(VolumeSize.Y, 1.0f), FMath::Max(VolumeSize.Z, 1.0f));
				MaskParams->OccupancyDim = FIntVector(OccDim, OccDim, OccDim);
				MaskParams->BlockCount = static_cast<uint32>(PackedBlockCount);
				for (int32 i = 0; i < RRFGI_MAX_BLOCK_VOLUMES; ++i)
				{
					MaskParams->BlockMin[i] = PackedBlockMin[i];
					MaskParams->BlockMax[i] = PackedBlockMax[i];
				}
				TShaderMapRef<FRRFGIOccupancyMaskCS> MaskShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
				FComputeShaderUtils::AddPass(
					GraphBuilder,
					RDG_EVENT_NAME("RRFGI.OccupancyMask"),
					MaskShader,
					MaskParams,
					FComputeShaderUtils::GetGroupCount(FIntVector(OccDim, OccDim, OccDim), FIntVector(4, 4, 4)));
			}

			TCHAR IrrDebugName[64];
			TCHAR VisDebugName[64];
			TCHAR GpuIrrName[64];
			TCHAR GpuVisName[64];
			FCString::Snprintf(IrrDebugName, UE_ARRAY_COUNT(IrrDebugName), TEXT("RRFGI.IrradianceVolume.%d"), Dim);
			FCString::Snprintf(VisDebugName, UE_ARRAY_COUNT(VisDebugName), TEXT("RRFGI.VisibilityVolume.%d"), Dim);
			FCString::Snprintf(GpuIrrName, UE_ARRAY_COUNT(GpuIrrName), TEXT("RRFGI.GpuIrradiance.%d"), Dim);
			FCString::Snprintf(GpuVisName, UE_ARRAY_COUNT(GpuVisName), TEXT("RRFGI.GpuVisibility.%d"), Dim);

			FRHITextureCreateDesc IrradianceDesc = FRHITextureCreateDesc::Create3D(
				IrrDebugName,
				Dim, Dim, Dim,
				PF_FloatRGBA);
			IrradianceDesc.AddFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::UAV);
			Result->IrradianceRHI = RHICmdList.CreateTexture(IrradianceDesc);

			FRHITextureCreateDesc VisibilityDesc = FRHITextureCreateDesc::Create3D(
				VisDebugName,
				Dim, Dim, Dim,
				PF_FloatRGBA);
			VisibilityDesc.AddFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::UAV);
			Result->VisibilityRHI = RHICmdList.CreateTexture(VisibilityDesc);

			FRDGTextureRef IrradianceRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(Result->IrradianceRHI, GpuIrrName));
			FRDGTextureRef VisibilityRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(Result->VisibilityRHI, GpuVisName));

			{
				FRRFGIGpuBakeCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIGpuBakeCS::FParameters>();
				Parameters->Occupancy = GraphBuilder.CreateSRV(FRDGBufferSRVDesc(OccupancyBuffer));
				Parameters->OutIrradiance = GraphBuilder.CreateUAV(IrradianceRDG);
				Parameters->OutVisibility = GraphBuilder.CreateUAV(VisibilityRDG);
				for (int32 i = 0; i < 16; ++i)
				{
					Parameters->LightPosRadius[i] = Packed[i].PosRadius;
					Parameters->LightColorSpot[i] = Packed[i].ColorSpot;
					Parameters->LightDirType[i] = Packed[i].DirType;
				}
				Parameters->VolumeWorldMin = VolumeMin;
				Parameters->VolumeWorldSize = FVector3f(FMath::Max(VolumeSize.X, 1.0f), FMath::Max(VolumeSize.Y, 1.0f), FMath::Max(VolumeSize.Z, 1.0f));
				Parameters->SkyColor = Sky;
				Parameters->VolumeDim = FIntVector(Dim, Dim, Dim);
				Parameters->OccupancyDim = FIntVector(OccDim, OccDim, OccDim);
				Parameters->LightCount = static_cast<uint32>(PackedCount);
				Parameters->SampleCount = static_cast<uint32>(SampleCount);
				Parameters->bSurfaceOnly = Settings.bSurfaceVoxelsOnly ? 1u : 0u;
				Parameters->bIncludeSky = Settings.bIncludeSky ? 1u : 0u;
				Parameters->bSoftShadows = Settings.bSoftAreaShadows ? 1u : 0u;
				Parameters->bBakeLightShadows = Settings.bBakeLightShadows ? 1u : 0u;
				Parameters->RayLength = FMath::Clamp(Settings.OcclusionRayLength, 40.0f, 4000.0f);
				Parameters->ShellCm = FMath::Clamp(Settings.SurfaceShellCm, 8.0f, 200.0f);
				Parameters->AOContrast = FMath::Clamp(Settings.AOContrast, 0.5f, 3.0f);
				Parameters->AOFalloff = FMath::Clamp(Settings.AOFalloff, 0.25f, 4.0f);
				Parameters->ShadowSoftnessCm = FMath::Clamp(Settings.BakedShadowSoftnessCm, 4.0f, 120.0f);

				TShaderMapRef<FRRFGIGpuBakeCS> ComputeShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
				FIntVector GroupCount(
					FMath::DivideAndRoundUp(Dim, 4),
					FMath::DivideAndRoundUp(Dim, 4),
					FMath::DivideAndRoundUp(Dim, 4));
				FComputeShaderUtils::AddPass(
					GraphBuilder,
					RDG_EVENT_NAME("RRFGI.GpuBake"),
					ComputeShader,
					Parameters,
					GroupCount);
			}

			{
				const FRDGTextureDesc VolDesc = FRDGTextureDesc::Create3D(
					FIntVector(Dim, Dim, Dim),
					PF_FloatRGBA,
					FClearValueBinding::Black,
					TexCreate_ShaderResource | TexCreate_UAV);
				FRDGTextureRef DirectRDG = GraphBuilder.CreateTexture(VolDesc, TEXT("RRFGI.Direct"));
				FRDGTextureRef AccRDG = GraphBuilder.CreateTexture(VolDesc, TEXT("RRFGI.BounceAcc"));
				FRDGTextureRef PropRDG = GraphBuilder.CreateTexture(VolDesc, TEXT("RRFGI.Propagate"));
				AddCopyTexturePass(GraphBuilder, IrradianceRDG, DirectRDG);
				AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(AccRDG), FLinearColor::Black);

				const FVector3f VolumeSizeSafe(
					FMath::Max(VolumeSize.X, 1.0f),
					FMath::Max(VolumeSize.Y, 1.0f),
					FMath::Max(VolumeSize.Z, 1.0f));
				const float VolumeMaxCm = FMath::Max3(VolumeSizeSafe.X, VolumeSizeSafe.Y, VolumeSizeSafe.Z);
				const float BounceRayCm = FMath::Clamp(
					FMath::Max(Settings.OcclusionRayLength, VolumeMaxCm * 0.72f),
					200.0f, 8000.0f);
				const int32 BounceSamples = FMath::Clamp(SampleCount, 8, 16);
				TShaderMapRef<FRRFGIGpuBounceCS> BounceShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
				TShaderMapRef<FRRFGIGpuPropagateCS> PropagateShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
				FIntVector GroupCount(
					FMath::DivideAndRoundUp(Dim, 4),
					FMath::DivideAndRoundUp(Dim, 4),
					FMath::DivideAndRoundUp(Dim, 4));

				if (BounceShader.IsValid())
				{
					for (int32 BounceIter = 0; BounceIter < BounceIters; ++BounceIter)
					{
						FRRFGIGpuBounceCS::FParameters* BounceParams = GraphBuilder.AllocParameters<FRRFGIGpuBounceCS::FParameters>();
						BounceParams->Occupancy = GraphBuilder.CreateSRV(FRDGBufferSRVDesc(OccupancyBuffer));
						BounceParams->DirectIrradiance = DirectRDG;
						BounceParams->AccIrradiance = AccRDG;
						BounceParams->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
						BounceParams->OutIrradiance = GraphBuilder.CreateUAV(IrradianceRDG);
						BounceParams->VolumeWorldMin = VolumeMin;
						BounceParams->VolumeWorldSize = VolumeSizeSafe;
						BounceParams->SkyColor = Sky;
						BounceParams->BounceAlbedo = FVector3f(0.62f, 0.58f, 0.50f);
						BounceParams->VolumeDim = FIntVector(Dim, Dim, Dim);
						BounceParams->OccupancyDim = FIntVector(OccDim, OccDim, OccDim);
						BounceParams->SampleCount = static_cast<uint32>(BounceSamples);
						BounceParams->BounceRayLength = BounceRayCm;
						BounceParams->ShellCm = FMath::Clamp(Settings.SurfaceShellCm, 8.0f, 200.0f);
						const float Strength = BounceIter == 0 ? BounceStrength.X : (BounceIter == 1 ? BounceStrength.Y : BounceStrength.Z);
						BounceParams->BounceScale = FMath::Clamp(Strength, 0.0f, 2.0f);
						FComputeShaderUtils::AddPass(
							GraphBuilder,
							RDG_EVENT_NAME("RRFGI.GpuBounce"),
							BounceShader,
							BounceParams,
							GroupCount);
						AddCopyTexturePass(GraphBuilder, IrradianceRDG, AccRDG);
					}
					UE_LOG(LogRRFGIGpuBake, Display, TEXT("RRF-GI %d-bounce gather: %.0f cm rays, %d samples."), BounceIters, BounceRayCm, BounceSamples);
				}
				else
				{
					UE_LOG(LogRRFGIGpuBake, Error, TEXT("RRF-GI bounce shader is missing. Using direct bake only."));
					AddCopyTexturePass(GraphBuilder, DirectRDG, IrradianceRDG);
				}

				if (PropagateShader.IsValid())
				{
					for (int32 PropIter = 0; PropIter < PropIters; ++PropIter)
					{
						AddCopyTexturePass(GraphBuilder, IrradianceRDG, PropRDG);
						FRRFGIGpuPropagateCS::FParameters* PropParams = GraphBuilder.AllocParameters<FRRFGIGpuPropagateCS::FParameters>();
						PropParams->Occupancy = GraphBuilder.CreateSRV(FRDGBufferSRVDesc(OccupancyBuffer));
						PropParams->InIrradiance = PropRDG;
						PropParams->PointClampSampler = TStaticSamplerState<SF_Point, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
						PropParams->OutIrradiance = GraphBuilder.CreateUAV(IrradianceRDG);
						PropParams->VolumeDim = FIntVector(Dim, Dim, Dim);
						PropParams->OccupancyDim = FIntVector(OccDim, OccDim, OccDim);
						PropParams->Bleed = 0.08f;
						FComputeShaderUtils::AddPass(
							GraphBuilder,
							RDG_EVENT_NAME("RRFGI.GpuPropagate"),
							PropagateShader,
							PropParams,
							GroupCount);
					}
				}

				AddVolumeFilterPasses(GraphBuilder, IrradianceRDG, VisibilityRDG, Dim, 2, 1);
			}

			GraphBuilder.Execute();
			Result->bSuccess = Result->IrradianceRHI.IsValid() && Result->VisibilityRHI.IsValid();
			Done->Trigger();
		});

	Slow.EnterProgressFrame(2.0f, NSLOCTEXT("RRFGI", "GpuBakeWait", "Waiting for GPU..."));
	FlushRenderingCommands();
	Done->Wait();
	FPlatformProcess::ReturnSynchEventToPool(Done);

	if (!Result->bSuccess)
	{
		return false;
	}

	OutIrradianceRHI = Result->IrradianceRHI;
	OutVisibilityRHI = Result->VisibilityRHI;
	return true;
}

void RRFGIEnqueuePreviewReadback(
	FTextureRHIRef IrradianceRHI,
	FTextureRHIRef VisibilityRHI,
	int32 Dim,
	TSharedPtr<FRHIGPUBufferReadback>& OutIrrReadback,
	TSharedPtr<FRHIGPUBufferReadback>& OutVisReadback,
	int32& OutPreviewDim,
	int32& OutPreviewCount)
{
	OutIrrReadback.Reset();
	OutVisReadback.Reset();
	OutPreviewDim = 0;
	OutPreviewCount = 0;
	if (!IrradianceRHI.IsValid() || !VisibilityRHI.IsValid() || Dim < 8)
	{
		return;
	}

	const int32 PreviewStride = FMath::Max(Dim / 32, 1);
	const int32 PreviewDim = FMath::DivideAndRoundUp(Dim, PreviewStride);
	const int32 PreviewCount = PreviewDim * PreviewDim * PreviewDim;
	TSharedPtr<FRHIGPUBufferReadback> IrrReadback = MakeShared<FRHIGPUBufferReadback>(TEXT("RRFGI.PreviewIrr"));
	TSharedPtr<FRHIGPUBufferReadback> VisReadback = MakeShared<FRHIGPUBufferReadback>(TEXT("RRFGI.PreviewVis"));
	ENQUEUE_RENDER_COMMAND(RRFGIPreviewReadback)(
		[IrradianceRHI, VisibilityRHI, Dim, PreviewStride, PreviewDim, PreviewCount, IrrReadback, VisReadback](FRHICommandListImmediate& RHICmdList)
		{
			FRDGBuilder GraphBuilder(RHICmdList);
			FRDGTextureRef IrradianceRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(IrradianceRHI, TEXT("RRFGI.PreviewIrrSrc")));
			FRDGTextureRef VisibilityRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(VisibilityRHI, TEXT("RRFGI.PreviewVisSrc")));
			FRDGBufferRef PreviewIrrBuffer = GraphBuilder.CreateBuffer(
				FRDGBufferDesc::CreateStructuredDesc(sizeof(FVector4f), PreviewCount),
				TEXT("RRFGI.PreviewIrr"));
			FRDGBufferRef PreviewVisBuffer = GraphBuilder.CreateBuffer(
				FRDGBufferDesc::CreateStructuredDesc(sizeof(FVector4f), PreviewCount),
				TEXT("RRFGI.PreviewVis"));
			FRRFGIGpuPreviewCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIGpuPreviewCS::FParameters>();
			Parameters->IrradianceVolume = IrradianceRDG;
			Parameters->VisibilityVolume = VisibilityRDG;
			Parameters->OutPreviewIrradiance = GraphBuilder.CreateUAV(FRDGBufferUAVDesc(PreviewIrrBuffer, PF_A32B32G32R32F));
			Parameters->OutPreviewVisibility = GraphBuilder.CreateUAV(FRDGBufferUAVDesc(PreviewVisBuffer, PF_A32B32G32R32F));
			Parameters->VolumeDim = FIntVector(Dim, Dim, Dim);
			Parameters->PreviewDim = PreviewDim;
			Parameters->PreviewStride = PreviewStride;
			TShaderMapRef<FRRFGIGpuPreviewCS> ComputeShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
			if (!ComputeShader.IsValid())
			{
				return;
			}
			FIntVector PreviewGroups(
				FMath::DivideAndRoundUp(PreviewDim, 4),
				FMath::DivideAndRoundUp(PreviewDim, 4),
				FMath::DivideAndRoundUp(PreviewDim, 4));
			FComputeShaderUtils::AddPass(
				GraphBuilder,
				RDG_EVENT_NAME("RRFGI.GpuPreview"),
				ComputeShader,
				Parameters,
				PreviewGroups);
			const uint32 PreviewBytes = static_cast<uint32>(PreviewCount * sizeof(FVector4f));
			AddEnqueueCopyPass(GraphBuilder, IrrReadback.Get(), PreviewIrrBuffer, PreviewBytes);
			AddEnqueueCopyPass(GraphBuilder, VisReadback.Get(), PreviewVisBuffer, PreviewBytes);
			GraphBuilder.Execute();
		});

	OutIrrReadback = IrrReadback;
	OutVisReadback = VisReadback;
	OutPreviewDim = PreviewDim;
	OutPreviewCount = PreviewCount;
}

namespace
{
	struct FGpuPacked4
	{
		uint32 X;
		uint32 Y;
		uint32 Z;
		uint32 W;
	};

	bool PollGpuReadback(const TSharedPtr<FRHIGPUBufferReadback>& Readback, const TCHAR* Label)
	{
		if (!Readback.IsValid())
		{
			return false;
		}

		FScopedSlowTask Slow(1.0f, FText::FromString(FString::Printf(TEXT("RRF-GI storing GI (%s)..."), Label)));
		Slow.MakeDialog(true);
		const double Start = FPlatformTime::Seconds();
		while (!Readback->IsReady())
		{
			Slow.EnterProgressFrame(0.0f);
			if (FPlatformTime::Seconds() - Start > 30.0)
			{
				UE_LOG(LogRRFGIGpuBake, Error, TEXT("RRF-GI store timed out waiting for %s."), Label);
				return false;
			}
			FPlatformProcess::Sleep(0.016f);
		}
		return true;
	}
}

bool RRFGIPackDenseBake(
	const TArray<FFloat16Color>& Irradiance,
	const TArray<FFloat16Color>& Visibility,
	int32 Dim,
	const FBox& WorldBounds,
	const FRRFGIStoredVolumeState& State,
	TArray<uint8>& OutBlob)
{
	OutBlob.Reset();
	if (!RRFGIDenseStoreFits(Dim))
	{
		UE_LOG(LogRRFGIGpuBake, Error,
			TEXT("RRF-GI cannot pack %d^3 into the level (too large). Recapture at 64-128."),
			Dim);
		return false;
	}
	const int64 VoxelCount64 = static_cast<int64>(Dim) * Dim * Dim;
	const int32 VoxelCount = static_cast<int32>(VoxelCount64);
	if (Irradiance.Num() != VoxelCount || Visibility.Num() != VoxelCount)
	{
		return false;
	}

	const int32 UncompressedBytes = static_cast<int32>(VoxelCount64 * 2 * static_cast<int64>(sizeof(FFloat16Color)));
	TArray<uint8> Raw;
	Raw.SetNumUninitialized(UncompressedBytes);
	FMemory::Memcpy(Raw.GetData(), Irradiance.GetData(), VoxelCount * sizeof(FFloat16Color));
	FMemory::Memcpy(Raw.GetData() + VoxelCount * sizeof(FFloat16Color), Visibility.GetData(), VoxelCount * sizeof(FFloat16Color));

	int32 PackedBytes = FCompression::CompressMemoryBound(NAME_Zlib, UncompressedBytes);
	TArray<uint8> Packed;
	Packed.SetNumUninitialized(PackedBytes);
	const bool bCompressedOk = FCompression::CompressMemory(
		NAME_Zlib,
		Packed.GetData(),
		PackedBytes,
		Raw.GetData(),
		UncompressedBytes);
	if (!bCompressedOk || PackedBytes <= 0 || PackedBytes >= UncompressedBytes)
	{
		Packed = MoveTemp(Raw);
		PackedBytes = UncompressedBytes;
	}
	else
	{
		Packed.SetNum(PackedBytes);
	}

	OutBlob.SetNumUninitialized(RRFGIBakeDenseHeaderBytes + PackedBytes);
	RRFGIWriteBakeHeader(OutBlob.GetData(), Dim, VoxelCount, WorldBounds, &State, RRFGIBakeMagicV4);
	const uint32 Sizes[2] = { static_cast<uint32>(UncompressedBytes), static_cast<uint32>(PackedBytes) };
	FMemory::Memcpy(OutBlob.GetData() + RRFGIBakeHeaderV3Bytes, Sizes, sizeof(Sizes));
	FMemory::Memcpy(OutBlob.GetData() + RRFGIBakeDenseHeaderBytes, Packed.GetData(), PackedBytes);

	if (OutBlob.Num() > RRFGIMaxStoreBytes)
	{
		UE_LOG(LogRRFGIGpuBake, Error,
			TEXT("RRF-GI refused to store %d^3 (%.2f MB). Files stay under 100 MB."),
			Dim, OutBlob.Num() / (1024.0f * 1024.0f));
		OutBlob.Reset();
		return false;
	}

	UE_LOG(LogRRFGIGpuBake, Display,
		TEXT("RRF-GI packed dense %d^3 volume (%.2f MB) into the level actor."),
		Dim, OutBlob.Num() / (1024.0f * 1024.0f));
	return true;
}

bool RRFGIUnpackDenseBake(
	const TArray<uint8>& Blob,
	TArray<FFloat16Color>& OutIrradiance,
	TArray<FFloat16Color>& OutVisibility,
	int32& OutDim,
	FBox& OutBounds)
{
	OutIrradiance.Reset();
	OutVisibility.Reset();
	OutDim = 0;
	OutBounds = FBox(ForceInit);
	int32 Count = 0;
	int32 HeaderBytes = 0;
	if (!RRFGIIsDenseBakeBlob(Blob) || !RRFGIParseBakeBlob(Blob, OutDim, Count, HeaderBytes, OutBounds))
	{
		return false;
	}

	const int32 VoxelCount = OutDim * OutDim * OutDim;
	uint32 Sizes[2] = { 0, 0 };
	FMemory::Memcpy(Sizes, Blob.GetData() + RRFGIBakeHeaderV3Bytes, sizeof(Sizes));
	const int32 UncompressedBytes = static_cast<int32>(Sizes[0]);
	const int32 PackedBytes = static_cast<int32>(Sizes[1]);
	if (VoxelCount != Count || UncompressedBytes != VoxelCount * 2 * static_cast<int32>(sizeof(FFloat16Color))
		|| PackedBytes <= 0 || Blob.Num() < RRFGIBakeDenseHeaderBytes + PackedBytes)
	{
		UE_LOG(LogRRFGIGpuBake, Error, TEXT("RRF-GI dense bake payload is the wrong size for %d^3."), OutDim);
		return false;
	}

	TArray<uint8> Raw;
	Raw.SetNumUninitialized(UncompressedBytes);
	const uint8* Packed = Blob.GetData() + RRFGIBakeDenseHeaderBytes;
	if (PackedBytes == UncompressedBytes)
	{
		FMemory::Memcpy(Raw.GetData(), Packed, UncompressedBytes);
	}
	else if (!FCompression::UncompressMemory(NAME_Zlib, Raw.GetData(), UncompressedBytes, Packed, PackedBytes))
	{
		UE_LOG(LogRRFGIGpuBake, Error, TEXT("RRF-GI could not decompress dense bake %d^3."), OutDim);
		return false;
	}

	OutIrradiance.SetNumUninitialized(VoxelCount);
	OutVisibility.SetNumUninitialized(VoxelCount);
	FMemory::Memcpy(OutIrradiance.GetData(), Raw.GetData(), VoxelCount * sizeof(FFloat16Color));
	FMemory::Memcpy(OutVisibility.GetData(), Raw.GetData() + VoxelCount * sizeof(FFloat16Color), VoxelCount * sizeof(FFloat16Color));
	return true;
}

bool RRFGIReadbackDenseVolume(
	FTextureRHIRef IrradianceRHI,
	FTextureRHIRef VisibilityRHI,
	int32 Dim,
	TArray<FFloat16Color>& OutIrradiance,
	TArray<FFloat16Color>& OutVisibility)
{
	OutIrradiance.Reset();
	OutVisibility.Reset();
	if (!IrradianceRHI.IsValid() || !VisibilityRHI.IsValid() || !RRFGIDenseStoreFits(Dim))
	{
		if (Dim >= 8)
		{
			UE_LOG(LogRRFGIGpuBake, Error,
				TEXT("RRF-GI cannot copy %d^3 from GPU (too large to store). Recapture at 64-128."),
				Dim);
		}
		return false;
	}

	const int32 VoxelCount = Dim * Dim * Dim;
	const uint32 PackedBytes = static_cast<uint32>(static_cast<int64>(VoxelCount) * 2 * 8);
	TSharedPtr<FRHIGPUBufferReadback> Readback = MakeShared<FRHIGPUBufferReadback>(TEXT("RRFGI.DenseDump"));
	TSharedRef<int32> bDispatched = MakeShared<int32>(0);

	ENQUEUE_RENDER_COMMAND(RRFGIDenseDump)(
		[IrradianceRHI, VisibilityRHI, Dim, VoxelCount, PackedBytes, Readback, bDispatched](FRHICommandListImmediate& RHICmdList)
		{
			TShaderMapRef<FRRFGIGpuDumpCS> ComputeShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
			if (!ComputeShader.IsValid())
			{
				return;
			}

			FRDGBuilder GraphBuilder(RHICmdList);
			TCHAR IrrName[64];
			TCHAR VisName[64];
			FCString::Snprintf(IrrName, UE_ARRAY_COUNT(IrrName), TEXT("RRFGI.DumpIrr.%d"), Dim);
			FCString::Snprintf(VisName, UE_ARRAY_COUNT(VisName), TEXT("RRFGI.DumpVis.%d"), Dim);
			FRDGTextureRef IrradianceRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(IrradianceRHI, IrrName));
			FRDGTextureRef VisibilityRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(VisibilityRHI, VisName));
			FRDGBufferRef PackedBuffer = GraphBuilder.CreateBuffer(
				FRDGBufferDesc::CreateStructuredDesc(8, VoxelCount * 2),
				TEXT("RRFGI.DensePacked"));
			FRRFGIGpuDumpCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIGpuDumpCS::FParameters>();
			Parameters->IrradianceVolume = IrradianceRDG;
			Parameters->VisibilityVolume = VisibilityRDG;
			Parameters->OutPacked = GraphBuilder.CreateUAV(PackedBuffer, PF_R32G32_UINT);
			Parameters->VolumeDim = FIntVector(Dim, Dim, Dim);
			Parameters->VoxelCount = static_cast<uint32>(VoxelCount);
			FIntVector Groups(
				FMath::DivideAndRoundUp(Dim, 4),
				FMath::DivideAndRoundUp(Dim, 4),
				FMath::DivideAndRoundUp(Dim, 4));
			FComputeShaderUtils::AddPass(
				GraphBuilder,
				RDG_EVENT_NAME("RRFGI.DenseDump"),
				ComputeShader,
				Parameters,
				Groups);
			AddEnqueueCopyPass(GraphBuilder, Readback.Get(), PackedBuffer, PackedBytes);
			GraphBuilder.Execute();
			*bDispatched = 1;
		});
	FlushRenderingCommands();

	if (*bDispatched == 0 || !PollGpuReadback(Readback, TEXT("dense volume")))
	{
		return false;
	}

	struct FCopy
	{
		TArray<FFloat16Color> Irradiance;
		TArray<FFloat16Color> Visibility;
		int32 bDone = 0;
	};
	TSharedRef<FCopy> Copy = MakeShared<FCopy>();
	ENQUEUE_RENDER_COMMAND(RRFGILockDenseDump)(
		[Readback, Copy, VoxelCount, PackedBytes](FRHICommandListImmediate&)
		{
			Copy->Irradiance.SetNumUninitialized(VoxelCount);
			Copy->Visibility.SetNumUninitialized(VoxelCount);
			if (const uint8* Src = static_cast<const uint8*>(Readback->Lock(PackedBytes)))
			{
				FMemory::Memcpy(Copy->Irradiance.GetData(), Src, VoxelCount * sizeof(FFloat16Color));
				FMemory::Memcpy(Copy->Visibility.GetData(), Src + VoxelCount * sizeof(FFloat16Color), VoxelCount * sizeof(FFloat16Color));
			}
			Readback->Unlock();
			FPlatformAtomics::InterlockedExchange(&Copy->bDone, 1);
		});
	FlushRenderingCommands();
	if (Copy->bDone == 0 || Copy->Irradiance.Num() != VoxelCount)
	{
		return false;
	}

	OutIrradiance = MoveTemp(Copy->Irradiance);
	OutVisibility = MoveTemp(Copy->Visibility);
	return true;
}

bool RRFGIReadbackGpuBake(
	FTextureRHIRef IrradianceRHI,
	FTextureRHIRef VisibilityRHI,
	int32 Dim,
	const FBox& WorldBounds,
	TArray<uint8>& OutBlob)
{
	OutBlob.Reset();
	if (!IrradianceRHI.IsValid() || !VisibilityRHI.IsValid() || Dim < 8)
	{
		return false;
	}

	const int32 MaxVoxels = FMath::Clamp(Dim * Dim * 48, 65536, 2 * 1024 * 1024);
	const uint32 PackStride = Dim >= 256 ? 2u : 1u;
	struct FCompactKeep
	{
		TRefCountPtr<FRDGPooledBuffer> Buffer;
	};
	struct FCountCopy
	{
		uint32 Count = 0;
		int32 bDone = 0;
	};
	struct FVoxelCopy
	{
		TArray<FGpuPacked4> Packed;
		int32 bDone = 0;
	};

	TSharedRef<FCompactKeep> Keep = MakeShared<FCompactKeep>();
	TSharedPtr<FRHIGPUBufferReadback> CountReadback = MakeShared<FRHIGPUBufferReadback>(TEXT("RRFGI.StoreCount"));
	ENQUEUE_RENDER_COMMAND(RRFGIGpuCompact)(
		[Keep, CountReadback, IrradianceRHI, VisibilityRHI, Dim, MaxVoxels, PackStride](FRHICommandListImmediate& RHICmdList)
		{
			FRDGBuilder GraphBuilder(RHICmdList);
			FRDGTextureRef IrradianceRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(IrradianceRHI, TEXT("RRFGI.StoreIrr")));
			FRDGTextureRef VisibilityRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(VisibilityRHI, TEXT("RRFGI.StoreVis")));
			FRDGBufferRef CountBuffer = GraphBuilder.CreateBuffer(
				FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), 1),
				TEXT("RRFGI.StoreCount"));
			FRDGBufferRef CompactBuffer = GraphBuilder.CreateBuffer(
				FRDGBufferDesc::CreateStructuredDesc(sizeof(FGpuPacked4), MaxVoxels * 2),
				TEXT("RRFGI.StoreCompact"));
			FRDGBufferUAVRef CountUAV = GraphBuilder.CreateUAV(CountBuffer, PF_R32_UINT);
			AddClearUAVPass(GraphBuilder, CountUAV, 0u);
			FRRFGIGpuPackCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIGpuPackCS::FParameters>();
			Parameters->IrradianceVolume = IrradianceRDG;
			Parameters->VisibilityVolume = VisibilityRDG;
			Parameters->OutCount = CountUAV;
			Parameters->OutVoxels = GraphBuilder.CreateUAV(CompactBuffer, PF_R32G32B32A32_UINT);
			Parameters->VolumeDim = FIntVector(Dim, Dim, Dim);
			Parameters->MaxVoxels = static_cast<uint32>(MaxVoxels);
			Parameters->PackStride = PackStride;
			TShaderMapRef<FRRFGIGpuPackCS> ComputeShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
			if (!ComputeShader.IsValid())
			{
				return;
			}
			FIntVector Groups(
				FMath::DivideAndRoundUp(Dim, 4),
				FMath::DivideAndRoundUp(Dim, 4),
				FMath::DivideAndRoundUp(Dim, 4));
			FComputeShaderUtils::AddPass(
				GraphBuilder,
				RDG_EVENT_NAME("RRFGI.CompactStore"),
				ComputeShader,
				Parameters,
				Groups);
			AddEnqueueCopyPass(GraphBuilder, CountReadback.Get(), CountBuffer, sizeof(uint32));
			GraphBuilder.QueueBufferExtraction(CompactBuffer, &Keep->Buffer, ERHIAccess::CopySrc);
			GraphBuilder.Execute();
		});
	FlushRenderingCommands();

	if (!PollGpuReadback(CountReadback, TEXT("count")))
	{
		return false;
	}

	TSharedRef<FCountCopy> CountCopy = MakeShared<FCountCopy>();
	ENQUEUE_RENDER_COMMAND(RRFGILockStoreCount)(
		[CountReadback, CountCopy](FRHICommandListImmediate&)
		{
			if (const uint32* CountPtr = static_cast<const uint32*>(CountReadback->Lock(sizeof(uint32))))
			{
				CountCopy->Count = *CountPtr;
			}
			CountReadback->Unlock();
			FPlatformAtomics::InterlockedExchange(&CountCopy->bDone, 1);
		});
	FlushRenderingCommands();

	const int32 VoxelCount = FMath::Min(static_cast<int32>(CountCopy->Count), MaxVoxels);
	if (VoxelCount <= 0 || !Keep->Buffer.IsValid())
	{
		UE_LOG(LogRRFGIGpuBake, Warning, TEXT("RRF-GI store found no surface voxels to keep."));
		return false;
	}
	if (CountCopy->Count > static_cast<uint32>(MaxVoxels))
	{
		UE_LOG(LogRRFGIGpuBake, Warning,
			TEXT("RRF-GI store clamped %u surface voxels to %d. Shrink the volume or shell if lighting looks incomplete."),
			CountCopy->Count, MaxVoxels);
	}

	TSharedPtr<FRHIGPUBufferReadback> VoxelReadback = MakeShared<FRHIGPUBufferReadback>(TEXT("RRFGI.StoreVoxels"));
	const uint32 VoxelBytes = static_cast<uint32>(VoxelCount * 2 * sizeof(FGpuPacked4));
	ENQUEUE_RENDER_COMMAND(RRFGICopyStoreVoxels)(
		[Keep, VoxelReadback, VoxelBytes](FRHICommandListImmediate& RHICmdList)
		{
			if (!Keep->Buffer.IsValid())
			{
				return;
			}
			FRDGBuilder GraphBuilder(RHICmdList);
			FRDGBufferRef CompactBuffer = GraphBuilder.RegisterExternalBuffer(Keep->Buffer);
			AddEnqueueCopyPass(GraphBuilder, VoxelReadback.Get(), CompactBuffer, VoxelBytes);
			GraphBuilder.Execute();
		});
	FlushRenderingCommands();

	if (!PollGpuReadback(VoxelReadback, TEXT("voxels")))
	{
		return false;
	}

	TSharedRef<FVoxelCopy> VoxelCopy = MakeShared<FVoxelCopy>();
	ENQUEUE_RENDER_COMMAND(RRFGILockStoreVoxels)(
		[VoxelReadback, VoxelCopy, VoxelCount, VoxelBytes](FRHICommandListImmediate&)
		{
			VoxelCopy->Packed.SetNumUninitialized(VoxelCount * 2);
			if (const FGpuPacked4* Src = static_cast<const FGpuPacked4*>(VoxelReadback->Lock(VoxelBytes)))
			{
				FMemory::Memcpy(VoxelCopy->Packed.GetData(), Src, VoxelBytes);
			}
			VoxelReadback->Unlock();
			FPlatformAtomics::InterlockedExchange(&VoxelCopy->bDone, 1);
		});
	FlushRenderingCommands();

	OutBlob.SetNumUninitialized(RRFGIBakeHeaderV3Bytes + VoxelCount * RRFGIBakeVoxelBytes);
	uint8* Blob = OutBlob.GetData();
	RRFGIWriteBakeHeader(Blob, Dim, VoxelCount, WorldBounds);
	uint8* Record = Blob + RRFGIBakeHeaderV3Bytes;
	for (int32 Index = 0; Index < VoxelCount; ++Index)
	{
		const FGpuPacked4 A = VoxelCopy->Packed[Index * 2 + 0];
		const FGpuPacked4 B = VoxelCopy->Packed[Index * 2 + 1];
		uint16 Fields[8];
		Fields[0] = static_cast<uint16>(A.Y);
		Fields[1] = static_cast<uint16>(A.Y >> 16);
		Fields[2] = static_cast<uint16>(A.Z);
		Fields[3] = static_cast<uint16>(A.Z >> 16);
		Fields[4] = static_cast<uint16>(A.W);
		Fields[5] = static_cast<uint16>(A.W >> 16);
		Fields[6] = static_cast<uint16>(B.X);
		Fields[7] = static_cast<uint16>(B.X >> 16);
		FMemory::Memcpy(Record, &A.X, sizeof(uint32));
		FMemory::Memcpy(Record + 4, Fields, sizeof(Fields));
		Record += RRFGIBakeVoxelBytes;
	}

	UE_LOG(LogRRFGIGpuBake, Display,
		TEXT("RRF-GI stored %d surface voxels (%.2f MB blob) from a %d^3 GPU volume."),
		VoxelCount, OutBlob.Num() / (1024.0f * 1024.0f), Dim);
	return OutBlob.Num() > RRFGIBakeHeaderV3Bytes;
}

bool RRFGIAreGpuRestoreShadersReady()
{
	if (!GIsRHIInitialized)
	{
		return false;
	}
	const FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
	if (!ShaderMap)
	{
		return false;
	}
	TShaderMapRef<FRRFGIGpuScatterCS> ScatterShader(ShaderMap);
	return ScatterShader.IsValid();
}

bool RRFGIRestoreGpuBake(
	const TArray<uint8>& Blob,
	FTextureRHIRef& OutIrradianceRHI,
	FTextureRHIRef& OutVisibilityRHI)
{
	OutIrradianceRHI.SafeRelease();
	OutVisibilityRHI.SafeRelease();
	int32 Dim = 0;
	int32 VoxelCount = 0;
	int32 HeaderBytes = 0;
	FBox Bounds;
	if (!RRFGIParseBakeBlob(Blob, Dim, VoxelCount, HeaderBytes, Bounds))
	{
		UE_LOG(LogRRFGIGpuBake, Error, TEXT("RRF-GI restore blob is missing or truncated (%d bytes)."), Blob.Num());
		return false;
	}
	if (RRFGIIsDenseBakeBlob(Blob) || VoxelCount > 65535 * 64)
	{
		UE_LOG(LogRRFGIGpuBake, Error,
			TEXT("RRF-GI GPU scatter restore refused for %d voxels (dense or over dispatch limit). Use the CPU unpack path."),
			VoxelCount);
		return false;
	}

	TArray<FGpuPacked4> Packed;
	Packed.SetNumUninitialized(VoxelCount * 2);
	const uint8* Record = Blob.GetData() + HeaderBytes;
	for (int32 Index = 0; Index < VoxelCount; ++Index)
	{
		uint32 Linear = 0;
		uint16 Fields[8];
		FMemory::Memcpy(&Linear, Record, sizeof(uint32));
		FMemory::Memcpy(Fields, Record + 4, sizeof(Fields));
		FGpuPacked4& A = Packed[Index * 2 + 0];
		FGpuPacked4& B = Packed[Index * 2 + 1];
		A.X = Linear;
		A.Y = static_cast<uint32>(Fields[0]) | (static_cast<uint32>(Fields[1]) << 16);
		A.Z = static_cast<uint32>(Fields[2]) | (static_cast<uint32>(Fields[3]) << 16);
		A.W = static_cast<uint32>(Fields[4]) | (static_cast<uint32>(Fields[5]) << 16);
		B.X = static_cast<uint32>(Fields[6]) | (static_cast<uint32>(Fields[7]) << 16);
		B.Y = 0;
		B.Z = 0;
		B.W = 0;
		Record += RRFGIBakeVoxelBytes;
	}

	struct FResult
	{
		FTextureRHIRef IrradianceRHI;
		FTextureRHIRef VisibilityRHI;
		bool bSuccess = false;
	};
	TSharedRef<FResult> Result = MakeShared<FResult>();
	TArray<FGpuPacked4> PackedCopy = MoveTemp(Packed);
	static int32 RestoreTextureId = 0;
	const int32 NameId = FPlatformAtomics::InterlockedIncrement(&RestoreTextureId);

	ENQUEUE_RENDER_COMMAND(RRFGIGpuRestore)(
		[Result, PackedCopy = MoveTemp(PackedCopy), Dim, VoxelCount, NameId](FRHICommandListImmediate& RHICmdList) mutable
		{
			FRDGBuilder GraphBuilder(RHICmdList);
			FRDGBufferRef VoxelBuffer = CreateStructuredBuffer(
				GraphBuilder,
				TEXT("RRFGI.RestoreVoxels"),
				PackedCopy,
				ERDGInitialDataFlags::None);

			TCHAR IrrDebugName[64];
			TCHAR VisDebugName[64];
			TCHAR RestoreIrrName[64];
			TCHAR RestoreVisName[64];
			FCString::Snprintf(IrrDebugName, UE_ARRAY_COUNT(IrrDebugName), TEXT("RRFGI.IrradianceVolume.%d.%d"), Dim, NameId);
			FCString::Snprintf(VisDebugName, UE_ARRAY_COUNT(VisDebugName), TEXT("RRFGI.VisibilityVolume.%d.%d"), Dim, NameId);
			FCString::Snprintf(RestoreIrrName, UE_ARRAY_COUNT(RestoreIrrName), TEXT("RRFGI.RestoreIrr.%d.%d"), Dim, NameId);
			FCString::Snprintf(RestoreVisName, UE_ARRAY_COUNT(RestoreVisName), TEXT("RRFGI.RestoreVis.%d.%d"), Dim, NameId);

			FRHITextureCreateDesc IrradianceDesc = FRHITextureCreateDesc::Create3D(
				IrrDebugName,
				Dim, Dim, Dim,
				PF_FloatRGBA);
			IrradianceDesc.AddFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::UAV);
			Result->IrradianceRHI = RHICmdList.CreateTexture(IrradianceDesc);

			FRHITextureCreateDesc VisibilityDesc = FRHITextureCreateDesc::Create3D(
				VisDebugName,
				Dim, Dim, Dim,
				PF_FloatRGBA);
			VisibilityDesc.AddFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::UAV);
			Result->VisibilityRHI = RHICmdList.CreateTexture(VisibilityDesc);

			FRDGTextureRef IrradianceRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(Result->IrradianceRHI, RestoreIrrName));
			FRDGTextureRef VisibilityRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(Result->VisibilityRHI, RestoreVisName));
			AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(IrradianceRDG), FLinearColor::Black);
			AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(VisibilityRDG), FLinearColor::Black);

			TShaderMapRef<FRRFGIGpuScatterCS> ComputeShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
			if (!ComputeShader.IsValid())
			{
				GraphBuilder.Execute();
				return;
			}

			FRRFGIGpuScatterCS::FParameters* Parameters = GraphBuilder.AllocParameters<FRRFGIGpuScatterCS::FParameters>();
			Parameters->Voxels = GraphBuilder.CreateSRV(FRDGBufferSRVDesc(VoxelBuffer));
			Parameters->OutIrradiance = GraphBuilder.CreateUAV(IrradianceRDG);
			Parameters->OutVisibility = GraphBuilder.CreateUAV(VisibilityRDG);
			Parameters->VolumeDim = FIntVector(Dim, Dim, Dim);
			Parameters->VoxelCount = static_cast<uint32>(VoxelCount);

			FComputeShaderUtils::AddPass(
				GraphBuilder,
				RDG_EVENT_NAME("RRFGI.RestoreScatter"),
				ComputeShader,
				Parameters,
				FComputeShaderUtils::GetGroupCount(VoxelCount, 64));
			AddVolumeFilterPasses(GraphBuilder, IrradianceRDG, VisibilityRDG, Dim, 2, 1);
			Result->bSuccess = true;
			GraphBuilder.Execute();
		});
	FlushRenderingCommands();

	if (!Result->bSuccess || !Result->IrradianceRHI.IsValid())
	{
		UE_LOG(LogRRFGIGpuBake, Error, TEXT("RRF-GI GPU restore failed for %d^3 (%d voxels)."), Dim, VoxelCount);
		return false;
	}

	OutIrradianceRHI = Result->IrradianceRHI;
	OutVisibilityRHI = Result->VisibilityRHI;
	UE_LOG(LogRRFGIGpuBake, Display,
		TEXT("RRF-GI restored %d surface voxels into a %d^3 GPU volume."),
		VoxelCount, Dim);
	return true;
}
