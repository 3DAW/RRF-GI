// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGISceneLights.h"
#include "UObject/UObjectIterator.h"
#include "Engine/World.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/LocalLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/RectLightComponent.h"

float RRFGIPackedLightAttenuation(const FRRFGIPackedLight& Light, const FVector3f& WorldPos, FVector3f& OutL)
{
	const float Type = Light.DirType.W;
	if (Type < 1.5f)
	{
		OutL = FVector3f(Light.DirType.X, Light.DirType.Y, Light.DirType.Z).GetSafeNormal();
		return 1.0f;
	}

	const FVector3f ToLight = FVector3f(Light.PosRadius.X, Light.PosRadius.Y, Light.PosRadius.Z) - WorldPos;
	const float Dist = ToLight.Length();
	OutL = ToLight / FMath::Max(Dist, 1e-4f);
	const float InvRadius = Light.PosRadius.W;
	const float X = FMath::Clamp(1.0f - Dist * InvRadius, 0.0f, 1.0f);
	float Atten = X * X;
	if (Type > 2.5f)
	{
		const FVector3f Axis = FVector3f(Light.DirType.X, Light.DirType.Y, Light.DirType.Z).GetSafeNormal();
		const float CosSpot = FMath::Clamp(FVector3f::DotProduct(OutL, -Axis), 0.0f, 1.0f);
		const float Outer = Light.ColorSpot.W;
		const float Spot = FMath::Clamp((CosSpot - Outer) / FMath::Max(1e-3f, 1.0f - Outer), 0.0f, 1.0f);
		Atten *= Spot * Spot;
	}
	return Atten;
}

int32 RRFGIGatherSceneLights(const UWorld* World, FRRFGIPackedLight* OutLights, int32 MaxLights, float BounceScale)
{
	if (!World || !OutLights || MaxLights <= 0)
	{
		return 0;
	}

	struct FCandidate
	{
		FRRFGIPackedLight Light;
		float Luminance = 0.0f;
	};

	TArray<FCandidate> Candidates;
	const float Scale = FMath::Max(BounceScale, 0.0f);

	auto Push = [&](const FVector3f& Position, float InvRadius, FLinearColor Color, const FVector3f& Direction, float SpotCos, float Type)
	{
		const float Lum = Color.GetLuminance();
		if (Lum <= 1e-5f)
		{
			return;
		}
		if (Lum > 6.0f)
		{
			Color *= 6.0f / Lum;
		}

		FCandidate& Candidate = Candidates.AddDefaulted_GetRef();
		Candidate.Light.PosRadius = FVector4f(Position, InvRadius);
		Candidate.Light.ColorSpot = FVector4f(FMath::Max(Color.R, 0.0f), FMath::Max(Color.G, 0.0f), FMath::Max(Color.B, 0.0f), SpotCos);
		Candidate.Light.DirType = FVector4f(Direction.GetSafeNormal(), Type);
		Candidate.Luminance = Color.GetLuminance();
	};

	for (TObjectIterator<UDirectionalLightComponent> It; It; ++It)
	{
		UDirectionalLightComponent* Light = *It;
		if (!Light || !Light->IsRegistered() || Light->GetWorld() != World || !Light->IsVisible())
		{
			continue;
		}

		Push(FVector3f::ZeroVector, 0.0f, Light->GetColoredLightBrightness() * Scale, -FVector3f(Light->GetDirection()), 0.0f, 1.0f);
	}

	for (TObjectIterator<ULocalLightComponent> It; It; ++It)
	{
		ULocalLightComponent* Light = *It;
		if (!Light || !Light->IsRegistered() || Light->GetWorld() != World || !Light->IsVisible())
		{
			continue;
		}

		FLinearColor Color = Light->GetColoredLightBrightness() * Scale;
		float Radius = FMath::Max(Light->AttenuationRadius, 1.0f);
		const FVector3f Position(Light->GetComponentLocation());
		const FVector3f Direction(Light->GetDirection());

		if (const URectLightComponent* Rect = Cast<URectLightComponent>(Light))
		{
			Radius += 0.5f * FMath::Max(Rect->SourceWidth, Rect->SourceHeight);
			const float SourceRadius = 0.5f * FMath::Max(Rect->SourceWidth, Rect->SourceHeight);
			Push(Position, 1.0f / Radius, Color, Direction, FMath::Max(SourceRadius, 1.0f), 2.0f);
		}
		else if (const USpotLightComponent* Spot = Cast<USpotLightComponent>(Light))
		{
			const float OuterCos = FMath::Cos(FMath::DegreesToRadians(FMath::Clamp(Spot->OuterConeAngle, 1.0f, 80.0f)));
			Push(Position, 1.0f / Radius, Color, Direction, OuterCos, 3.0f);
		}
		else
		{
			Push(Position, 1.0f / Radius, Color, Direction, 0.0f, 2.0f);
		}
	}

	Candidates.Sort([](const FCandidate& A, const FCandidate& B)
	{
		return A.Luminance > B.Luminance;
	});

	const int32 Count = FMath::Min(MaxLights, Candidates.Num());
	for (int32 i = 0; i < Count; ++i)
	{
		OutLights[i] = Candidates[i].Light;
	}
	return Count;
}
