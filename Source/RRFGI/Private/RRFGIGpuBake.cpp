// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIGpuBake.h"
#include "RRFGIShaders.h"
#include "Engine/World.h"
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
#include "RenderingThread.h"
#include "RendererInterface.h"
#include "RenderTargetPool.h"
#include "Containers/StaticArray.h"
#include "RHIGPUReadback.h"
#include "Math/Float16.h"
#include "UObject/UObjectIterator.h"
#include "HAL/PlatformAtomics.h"
#include "Misc/ScopedSlowTask.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#if WITH_EDITORONLY_DATA
#include "MeshDescription.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogRRFGIGpuBake, Log, All);

namespace
{
	int32 GpuSampleCount(const FRRFGIBakeSettings& Settings)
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

	void AppendFromRenderLOD(
		TArray<FVector4f>& Vertices,
		const UStaticMesh* Mesh,
		const FTransform& Transform,
		const FBox& WorldBounds,
		int32 MaxVertices)
	{
		if (!Mesh || !Mesh->GetRenderData() || Mesh->GetRenderData()->LODResources.Num() == 0)
		{
			return;
		}

		const FStaticMeshLODResources& LOD = Mesh->GetRenderData()->LODResources[0];
		const FPositionVertexBuffer& Positions = LOD.VertexBuffers.PositionVertexBuffer;
		if (Positions.GetAllocatedSize() == 0 || LOD.IndexBuffer.GetAllocatedSize() == 0)
		{
			return;
		}

		const FIndexArrayView Indices = LOD.IndexBuffer.GetArrayView();
		const int32 IndexCount = Indices.Num();
		if (IndexCount < 3)
		{
			return;
		}

		for (int32 I = 0; I + 2 < IndexCount && Vertices.Num() + 3 <= MaxVertices; I += 3)
		{
			const FVector A = Transform.TransformPosition(FVector(Positions.VertexPosition(Indices[I])));
			const FVector B = Transform.TransformPosition(FVector(Positions.VertexPosition(Indices[I + 1])));
			const FVector C = Transform.TransformPosition(FVector(Positions.VertexPosition(Indices[I + 2])));
			AppendTriangle(Vertices, A, B, C, WorldBounds, MaxVertices);
		}
	}

#if WITH_EDITORONLY_DATA
	void AppendFromMeshDescription(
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

		const FMeshDescription* Description = Mesh->GetMeshDescription(0);
		if (!Description || Description->Triangles().Num() == 0)
		{
			return;
		}

		const TVertexAttributesRef<const FVector3f> VertexPositions = Description->GetVertexPositions();
		for (const FTriangleID TriangleID : Description->Triangles().GetElementIDs())
		{
			if (Vertices.Num() + 3 > MaxVertices)
			{
				return;
			}

			const TArrayView<const FVertexID> TriVerts = Description->GetTriangleVertices(TriangleID);
			if (TriVerts.Num() < 3)
			{
				continue;
			}

			const FVector A = Transform.TransformPosition(FVector(VertexPositions[TriVerts[0]]));
			const FVector B = Transform.TransformPosition(FVector(VertexPositions[TriVerts[1]]));
			const FVector C = Transform.TransformPosition(FVector(VertexPositions[TriVerts[2]]));
			AppendTriangle(Vertices, A, B, C, WorldBounds, MaxVertices);
		}
	}
#endif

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

		const int32 CountBefore = Vertices.Num();
		AppendFromRenderLOD(Vertices, Mesh, Transform, WorldBounds, MaxVertices);
#if WITH_EDITORONLY_DATA
		if (Vertices.Num() == CountBefore)
		{
			AppendFromMeshDescription(Vertices, Mesh, Transform, WorldBounds, MaxVertices);
		}
#endif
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
	FTextureRHIRef& OutVisibilityRHI)
{
	if (!World || !Lights)
	{
		return false;
	}

	const int32 RequestedDim = RRFGIRequestedBakeDim(Settings.Resolution);
	const int32 Dim = RRFGIGpuVolumeDim(RequestedDim);
	const int32 OccDim = FMath::Clamp(Dim <= 128 ? Dim * 2 : Dim, Dim, RRFGI_MAX_GPU_VOLUME_DIM);
	if (RequestedDim != Dim)
	{
		UE_LOG(LogRRFGIGpuBake, Warning,
			TEXT("RRF-GI bake resolution %d clamped to %d (dense GPU volume VRAM limit). 1024–2048 need a sparse field."),
			RequestedDim, Dim);
	}
	const int32 SampleCount = GpuSampleCount(Settings);
	const int32 MaxVertices = 2000000 * 3;

	TArray<FVector4f> Vertices;
	Vertices.Reserve(FMath::Min(MaxVertices, 500000));

	for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
	{
		UStaticMeshComponent* Component = *It;
		if (!Component || !Component->IsRegistered() || Component->GetWorld() != World || !Component->IsVisible())
		{
			continue;
		}
		if (IgnoreActor && Component->GetOwner() == IgnoreActor)
		{
			continue;
		}

		if (const UInstancedStaticMeshComponent* ISM = Cast<UInstancedStaticMeshComponent>(Component))
		{
			const int32 InstanceCount = ISM->GetInstanceCount();
			for (int32 InstanceIndex = 0; InstanceIndex < InstanceCount && Vertices.Num() < MaxVertices; ++InstanceIndex)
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

	const uint32 TriangleCount = static_cast<uint32>(Vertices.Num() / 3);
	UE_LOG(LogRRFGIGpuBake, Display, TEXT("RRF-GI GPU bake: %u triangles, occupancy %d^3, GI %d^3, %d rays."),
		TriangleCount, OccDim, Dim, SampleCount);

	if (TriangleCount == 0)
	{
		UE_LOG(LogRRFGIGpuBake, Warning, TEXT("RRF-GI GPU bake: no static mesh triangles in the volume."));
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
	const FVector3f VolumeMin(WorldBounds.Min);
	const FVector3f VolumeSize(WorldBounds.Max - WorldBounds.Min);
	const FVector3f Sky(SkyColor.R, SkyColor.G, SkyColor.B);

	ENQUEUE_RENDER_COMMAND(RRFGIGpuBake)(
		[Result, Done, VerticesCopy = MoveTemp(VerticesCopy), Packed, PackedCount, VolumeMin, VolumeSize, Sky, Dim, OccDim, SampleCount, Settings, TriangleCount]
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

			FRHITextureCreateDesc IrradianceDesc = FRHITextureCreateDesc::Create3D(
				TEXT("RRFGI.IrradianceVolume"),
				Dim, Dim, Dim,
				PF_FloatRGBA);
			IrradianceDesc.AddFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::UAV);
			Result->IrradianceRHI = RHICreateTexture(IrradianceDesc);

			FRHITextureCreateDesc VisibilityDesc = FRHITextureCreateDesc::Create3D(
				TEXT("RRFGI.VisibilityVolume"),
				Dim, Dim, Dim,
				PF_FloatRGBA);
			VisibilityDesc.AddFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::UAV);
			Result->VisibilityRHI = RHICreateTexture(VisibilityDesc);

			FRDGTextureRef IrradianceRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(Result->IrradianceRHI, TEXT("RRFGI.GpuIrradiance")));
			FRDGTextureRef VisibilityRDG = GraphBuilder.RegisterExternalTexture(CreateRenderTarget(Result->VisibilityRHI, TEXT("RRFGI.GpuVisibility")));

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
				Parameters->RayLength = FMath::Clamp(Settings.OcclusionRayLength, 40.0f, 800.0f);
				Parameters->ShellCm = FMath::Clamp(Settings.SurfaceShellCm, 16.0f, 200.0f);
				Parameters->AOContrast = FMath::Clamp(Settings.AOContrast, 0.5f, 3.0f);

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

			GraphBuilder.Execute();
			Result->bSuccess = Result->IrradianceRHI.IsValid() && Result->VisibilityRHI.IsValid();
			Done->Trigger();
		});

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
	constexpr uint32 RRFGIBakeMagic = 0x31464752u;
	constexpr int32 RRFGIBakeHeaderBytes = 12;
	constexpr int32 RRFGIBakeVoxelBytes = 20;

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

bool RRFGIReadbackGpuBake(
	FTextureRHIRef IrradianceRHI,
	FTextureRHIRef VisibilityRHI,
	int32 Dim,
	TArray<uint8>& OutBlob)
{
	OutBlob.Reset();
	if (!IrradianceRHI.IsValid() || !VisibilityRHI.IsValid() || Dim < 8)
	{
		return false;
	}

	const int32 MaxVoxels = FMath::Clamp(Dim * Dim * 16, 65536, 4 * 1024 * 1024);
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
		[Keep, CountReadback, IrradianceRHI, VisibilityRHI, Dim, MaxVoxels](FRHICommandListImmediate& RHICmdList)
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

	OutBlob.SetNumUninitialized(RRFGIBakeHeaderBytes + VoxelCount * RRFGIBakeVoxelBytes);
	uint8* Blob = OutBlob.GetData();
	const uint32 Header[3] = { RRFGIBakeMagic, static_cast<uint32>(Dim), static_cast<uint32>(VoxelCount) };
	FMemory::Memcpy(Blob, Header, sizeof(Header));
	uint8* Record = Blob + RRFGIBakeHeaderBytes;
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
	return OutBlob.Num() > RRFGIBakeHeaderBytes;
}
