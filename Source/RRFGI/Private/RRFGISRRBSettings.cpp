// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGISRRBSettings.h"
#include "HAL/IConsoleManager.h"

namespace RRFGISRRB
{
	static TAutoConsoleVariable<int32> CVarEnable(
		TEXT("r.RRFGI.SRRB.Enable"),
		0,
		TEXT("Enable GPU Sparse Residual Radiance Bricks runtime blend. 0=baseline RRF-GI only."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<int32> CVarDebugMode(
		TEXT("r.RRFGI.SRRB.DebugMode"),
		0,
		TEXT("0=off 1=brick exists 2=residual RGB 3=base+residual 4=reconstruction error 5=occupancy"),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<float> CVarErrorThreshold(
		TEXT("r.RRFGI.SRRB.ErrorThreshold"),
		0.03f,
		TEXT("Residual error threshold for keep-mask classification."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<int32> CVarMaxBricks(
		TEXT("r.RRFGI.SRRB.MaxBricks"),
		SRRB_DEFAULT_MAX_BRICKS,
		TEXT("Maximum sparse bricks allocated during bake."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<int32> CVarMaxPayloadMB(
		TEXT("r.RRFGI.SRRB.MaxPayloadMB"),
		64,
		TEXT("Maximum compressed payload size in megabytes."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<float> CVarMaxResidual(
		TEXT("r.RRFGI.SRRB.MaxResidual"),
		8.0f,
		TEXT("Clamp magnitude for residual radiance during bake."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<float> CVarRuntimeBlend(
		TEXT("r.RRFGI.SRRB.RuntimeBlend"),
		0.0f,
		TEXT("Runtime residual blend weight. 0=baseline only."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<int32> CVarValidateOnly(
		TEXT("r.RRFGI.SRRB.ValidateOnly"),
		1,
		TEXT("Bake validates reconstruction without storing payload when 1."),
		ECVF_RenderThreadSafe);

	static TAutoConsoleVariable<int32> CVarLogStats(
		TEXT("r.RRFGI.SRRB.LogStats"),
		1,
		TEXT("Log [SRRB] build statistics."),
		ECVF_RenderThreadSafe);

	void RegisterConsoleVariables()
	{
		// CVars self-register via TAutoConsoleVariable.
	}

	FSRRBBuildSettings GetBuildSettings()
	{
		// BuildTest runs on the render thread — never use GetValueOnGameThread here
		// (that asserts GetShadowIndex() == 0).
		FSRRBBuildSettings S;
		S.ErrorThreshold = FMath::Max(CVarErrorThreshold.GetValueOnAnyThread(), 1e-4f);
		S.MaxBricks = FMath::Clamp(CVarMaxBricks.GetValueOnAnyThread(), 64, 16384);
		S.MaxPayloadMB = FMath::Clamp(CVarMaxPayloadMB.GetValueOnAnyThread(), 1, 256);
		S.MaxResidual = FMath::Max(CVarMaxResidual.GetValueOnAnyThread(), 0.01f);
		S.bValidateOnly = CVarValidateOnly.GetValueOnAnyThread() != 0;
		S.bLogStats = CVarLogStats.GetValueOnAnyThread() != 0;
		return S;
	}

	float GetRuntimeBlend()
	{
		return FMath::Clamp(CVarRuntimeBlend.GetValueOnAnyThread(), 0.0f, 1.0f);
	}

	bool IsEnabled()
	{
		return CVarEnable.GetValueOnAnyThread() != 0;
	}

	int32 GetDebugMode()
	{
		return FMath::Clamp(CVarDebugMode.GetValueOnAnyThread(), 0, 5);
	}
}
