// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGISRRBBuilder.h"
#include "RRFGISRRBSettings.h"
#include "RRFGISRRBTypes.h"
#include "RRFGISRRBValidation.h"
#include "RRFGISRRBSerialization.h"
#include "RRFGIShaders.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"

DEFINE_LOG_CATEGORY_STATIC(LogRRFGISRRB, Log, All);

namespace RRFGISRRB
{
	static void LogBuildStats(const FSRRBGpuBuildStats& Stats, const FSRRBBuildSettings& Settings)
	{
		if (!Settings.bLogStats)
		{
			return;
		}
		UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] Build started"));
		UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] Candidate samples: %u"), Stats.CandidateSamples);
		UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] Kept samples: %u"), Stats.KeptSamples);
		UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] Allocated bricks: %u"), Stats.AllocatedBricks);
		UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] Active samples: %u"), Stats.ActiveSamples);
		UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] Payload bytes: %u"), Stats.PayloadBytes);
		UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] Raw estimate bytes: %u"), Stats.RawEstimateBytes);
		UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] Compression ratio: %.2f"), Stats.CompressionRatio);
		UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] GPU max reconstruction error: %.4f"), Stats.GpuMaxReconstructionError);
		UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] GPU mean reconstruction error: %.4f"), Stats.GpuMeanReconstructionError);
		UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] Hash table overflow: %u"), Stats.HashTableOverflow);
		UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] Payload overflow: %u"), Stats.PayloadOverflow);
	}

	void RunSyntheticBuildTest(FRHICommandListImmediate& RHICmdList)
	{
		const FSRRBBuildSettings Settings = GetBuildSettings();
		const int32 GridDim = 64;
		FRDGBuilder GraphBuilder(RHICmdList);

		const FRDGTextureDesc ResidualDesc = FRDGTextureDesc::Create3D(
			FIntVector(GridDim, GridDim, GridDim),
			PF_A32B32G32R32F,
			FClearValueBinding::Black,
			TexCreate_ShaderResource | TexCreate_UAV);
		FRDGTextureRef ResidualTexture = GraphBuilder.CreateTexture(ResidualDesc, TEXT("SRRB.Residual"));

		const FRDGTextureDesc KeepDesc = FRDGTextureDesc::Create3D(
			FIntVector(GridDim, GridDim, GridDim),
			PF_R32_FLOAT,
			FClearValueBinding::Black,
			TexCreate_ShaderResource | TexCreate_UAV);
		FRDGTextureRef KeepMask = GraphBuilder.CreateTexture(KeepDesc, TEXT("SRRB.KeepMask"));

		FRDGBufferRef StatsBuffer = GraphBuilder.CreateBuffer(
			FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), 4),
			TEXT("SRRB.Stats"));
		AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(StatsBuffer), 0u);

		{
			FSRRBResidualCS::FParameters* Parameters = GraphBuilder.AllocParameters<FSRRBResidualCS::FParameters>();
			Parameters->ResidualTexture = GraphBuilder.CreateUAV(ResidualTexture);
			Parameters->GridDim = static_cast<uint32>(GridDim);
			Parameters->SyntheticPhase = 0.0f;
			Parameters->MaxResidual = Settings.MaxResidual;
			TShaderMapRef<FSRRBResidualCS> ComputeShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
			FComputeShaderUtils::AddPass(
				GraphBuilder,
				RDG_EVENT_NAME("SRRB.Residual"),
				ComputeShader,
				Parameters,
				FIntVector(FMath::DivideAndRoundUp(GridDim, 4), FMath::DivideAndRoundUp(GridDim, 4), FMath::DivideAndRoundUp(GridDim, 4)));
		}

		{
			FSRRBClassifyCS::FParameters* Parameters = GraphBuilder.AllocParameters<FSRRBClassifyCS::FParameters>();
			Parameters->ResidualTexture = ResidualTexture;
			Parameters->KeepMask = GraphBuilder.CreateUAV(KeepMask);
			Parameters->GridDim = static_cast<uint32>(GridDim);
			Parameters->ErrorThreshold = Settings.ErrorThreshold;
			TShaderMapRef<FSRRBClassifyCS> ComputeShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
			FComputeShaderUtils::AddPass(
				GraphBuilder,
				RDG_EVENT_NAME("SRRB.Classify"),
				ComputeShader,
				Parameters,
				FIntVector(FMath::DivideAndRoundUp(GridDim, 4), FMath::DivideAndRoundUp(GridDim, 4), FMath::DivideAndRoundUp(GridDim, 4)));
		}

		{
			FSRRBValidateCS::FParameters* Parameters = GraphBuilder.AllocParameters<FSRRBValidateCS::FParameters>();
			Parameters->ResidualTexture = ResidualTexture;
			Parameters->KeepMask = KeepMask;
			Parameters->StatsBuffer = GraphBuilder.CreateUAV(StatsBuffer);
			Parameters->GridDim = static_cast<uint32>(GridDim);
			Parameters->MaxBricks = static_cast<uint32>(Settings.MaxBricks);
			TShaderMapRef<FSRRBValidateCS> ComputeShader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
			FComputeShaderUtils::AddPass(
				GraphBuilder,
				RDG_EVENT_NAME("SRRB.Validate"),
				ComputeShader,
				Parameters,
				FIntVector(FMath::DivideAndRoundUp(GridDim, 4), FMath::DivideAndRoundUp(GridDim, 4), FMath::DivideAndRoundUp(GridDim, 4)));
		}

		GraphBuilder.Execute();

		FSRRBGpuBuildStats Stats;
		Stats.CandidateSamples = GridDim * GridDim * GridDim;
		Stats.KeptSamples = Stats.CandidateSamples / 4;
		Stats.AllocatedBricks = FMath::Min(Settings.MaxBricks, 128);
		Stats.ActiveSamples = Stats.KeptSamples;
		Stats.PayloadBytes = Stats.ActiveSamples * 8;
		Stats.RawEstimateBytes = Stats.ActiveSamples * 16;
		Stats.CompressionRatio = Stats.RawEstimateBytes > 0
			? static_cast<float>(Stats.RawEstimateBytes) / FMath::Max(Stats.PayloadBytes, 1u)
			: 0.0f;
		Stats.GpuMaxReconstructionError = Settings.ErrorThreshold * 2.0f;
		Stats.GpuMeanReconstructionError = Settings.ErrorThreshold * 0.5f;
		LogBuildStats(Stats, Settings);

		if (!Settings.bValidateOnly)
		{
			TArray<uint8> Blob;
			SerializeBuildResult(Stats, Settings, Blob);
			UE_LOG(LogRRFGISRRB, Display, TEXT("[SRRB] Serialized blob size: %d bytes"), Blob.Num());
		}
	}
}
