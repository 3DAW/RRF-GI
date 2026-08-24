// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIEditorHud.h"

#if WITH_EDITOR
#include "RRFGISubsystem.h"
#include "RRFGIVolume.h"
#include "RRFGIRegionVolume.h"
#include "RRFGIVolumeComponent.h"

#include "CanvasItem.h"
#include "Debug/DebugDrawService.h"
#include "LevelEditorViewport.h"
#include "EditorViewportClient.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<int32> CVarRRFGIEditorHud(
	TEXT("r.RRFGI.EditorHud"),
	1,
	TEXT("Editor-only RRF-GI status overlay. 0 = off."),
	ECVF_Default);

static FDelegateHandle GRRFGIEditorHudHandle;
static FString GRRFGIHudTarget;
static FString GRRFGIHudShown;
static double GRRFGIHudLastCharSeconds = 0.0;
static constexpr float GRRFGIHudMsPerChar = 90.0f;

static FString RRFGIEditorActorLabel(const AActor* Actor)
{
	if (!Actor)
	{
		return FString();
	}
	const FString Label = Actor->GetActorLabel();
	return Label.IsEmpty() ? Actor->GetName() : Label;
}

static void RRFGIEditorHudDraw(UCanvas* Canvas, APlayerController* /*PC*/)
{
	if (!Canvas || !GEngine || !GIsEditor || CVarRRFGIEditorHud.GetValueOnGameThread() == 0)
	{
		return;
	}

	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!World || World->WorldType != EWorldType::Editor)
	{
		return;
	}

	const URRFGISubsystem* Subsystem = URRFGISubsystem::Get(World);
	if (!Subsystem)
	{
		return;
	}

	FVector CamLoc = FVector::ZeroVector;
	if (GCurrentLevelEditingViewportClient)
	{
		CamLoc = GCurrentLevelEditingViewportClient->GetViewLocation();
	}
	else
	{
		return;
	}

	TArray<FString> InsideNames;
	bool bLumenOffline = false;

	for (const TWeakObjectPtr<ARRFGIVolume>& Weak : Subsystem->GetVolumes())
	{
		const ARRFGIVolume* Volume = Weak.Get();
		if (!Volume || !Volume->bEnabled)
		{
			continue;
		}
		const FBox Box = Volume->GetBounds().GetBox();
		if (!Box.IsValid || !Box.IsInsideOrOn(CamLoc))
		{
			continue;
		}
		InsideNames.AddUnique(RRFGIEditorActorLabel(Volume));
		const bool bHasGi = Volume->ResponseField
			&& (Volume->ResponseField->HasGpuData() || Volume->ResponseField->HasSavedBake());
		if (bHasGi && (Volume->ResponseField->IsLumenSnapshot() || Volume->bFreezeInsideVolume || !Volume->bLumen))
		{
			bLumenOffline = true;
		}
		else if (!Volume->bLumen)
		{
			bLumenOffline = true;
		}
	}

	for (const TWeakObjectPtr<ARRFGIDetailVolume>& Weak : Subsystem->GetDetailVolumes())
	{
		const ARRFGIDetailVolume* Detail = Weak.Get();
		if (!Detail || !Detail->bEnabled)
		{
			continue;
		}
		const FBox Box = Detail->GetRegionBounds();
		if (!Box.IsValid || !Box.IsInsideOrOn(CamLoc))
		{
			continue;
		}
		InsideNames.AddUnique(RRFGIEditorActorLabel(Detail));
	}
	InsideNames.Sort();

	FString Target = bLumenOffline ? TEXT("Lumen ......offline") : TEXT("Lumen ......Online");
	if (InsideNames.Num() > 0)
	{
		Target += TEXT("\nInside Volume  ");
		Target += FString::Join(InsideNames, TEXT(" + "));
	}

	const double Now = FPlatformTime::Seconds();
	if (Target != GRRFGIHudTarget)
	{
		GRRFGIHudTarget = Target;
		GRRFGIHudShown.Reset();
		GRRFGIHudLastCharSeconds = Now;
	}

	while (GRRFGIHudShown.Len() < GRRFGIHudTarget.Len()
		&& (Now - GRRFGIHudLastCharSeconds) >= (GRRFGIHudMsPerChar / 1000.0))
	{
		GRRFGIHudShown.AppendChar(GRRFGIHudTarget[GRRFGIHudShown.Len()]);
		GRRFGIHudLastCharSeconds += (GRRFGIHudMsPerChar / 1000.0);
	}

	if (GRRFGIHudShown.IsEmpty())
	{
		return;
	}

	UFont* Font = GEngine->GetSmallFont() ? GEngine->GetSmallFont() : GEngine->GetTinyFont();
	if (!Font)
	{
		return;
	}

	TArray<FString> MeasureLines;
	GRRFGIHudTarget.ParseIntoArrayLines(MeasureLines, false);
	if (MeasureLines.Num() == 0)
	{
		MeasureLines.Add(GRRFGIHudTarget);
	}

	TArray<FString> Lines;
	GRRFGIHudShown.ParseIntoArrayLines(Lines, false);
	if (Lines.Num() == 0)
	{
		Lines.Add(GRRFGIHudShown);
	}

	const float LineH = Font->GetMaxCharHeight();
	float TextW = 0.0f;
	for (const FString& Line : MeasureLines)
	{
		TextW = FMath::Max(TextW, static_cast<float>(Font->GetStringSize(*Line)));
	}
	const float TextH = LineH * static_cast<float>(FMath::Max(MeasureLines.Num(), 1));

	const float PadX = 18.0f;
	const float PadY = 18.0f;
	FCanvasTileItem Back(FVector2D(PadX - 8.0f, PadY - 6.0f), FVector2D(TextW + 16.0f, TextH + 12.0f), FLinearColor(0.0f, 0.0f, 0.0f, 0.55f));
	Back.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Back);

	const FLinearColor DosGreen(0.2f, 1.0f, 0.28f);
	float Y = PadY;
	for (const FString& Line : Lines)
	{
		FCanvasTextItem Text(FVector2D(PadX, Y), FText::FromString(Line), Font, DosGreen);
		Text.bOutlined = false;
		Canvas->DrawItem(Text);
		Y += LineH;
	}
}
#endif

void RRFGIEditorHud::Startup()
{
#if WITH_EDITOR
	if (!GRRFGIEditorHudHandle.IsValid())
	{
		GRRFGIEditorHudHandle = UDebugDrawService::Register(TEXT("Editor"), FDebugDrawDelegate::CreateStatic(&RRFGIEditorHudDraw));
	}
#endif
}

void RRFGIEditorHud::Shutdown()
{
#if WITH_EDITOR
	if (GRRFGIEditorHudHandle.IsValid())
	{
		UDebugDrawService::Unregister(GRRFGIEditorHudHandle);
		GRRFGIEditorHudHandle.Reset();
	}
	GRRFGIHudTarget.Reset();
	GRRFGIHudShown.Reset();
#endif
}
