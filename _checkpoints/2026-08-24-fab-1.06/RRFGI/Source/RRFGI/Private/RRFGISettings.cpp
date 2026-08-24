// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGISettings.h"

URRFGISettings::URRFGISettings()
{
	CategoryName = TEXT("Plugins");
}

void URRFGISettings::ApplyDenoisePreset()
{
	switch (DenoisePreset)
	{
	case ERRFGIDenoisePreset::Off:
		bDenoise = false;
		break;
	case ERRFGIDenoisePreset::FastBilateral:
		bDenoise = true;
		DenoiseMethod = ERRFGIDenoiseMethod::Bilateral;
		DenoiseIterations = 1;
		DenoiseStrength = 1.0f;
		DenoiseSigmaSpatial = 2.2f;
		DenoiseSigmaRange = 0.16f;
		break;
	case ERRFGIDenoisePreset::BalancedATrous:
		bDenoise = true;
		DenoiseMethod = ERRFGIDenoiseMethod::ATrous;
		DenoiseIterations = 4;
		DenoiseStrength = 1.0f;
		DenoiseSigmaRange = 0.18f;
		break;
	case ERRFGIDenoisePreset::QualityNLM:
		bDenoise = true;
		DenoiseMethod = ERRFGIDenoiseMethod::NonLocalMeans;
		DenoiseIterations = 1;
		DenoiseStrength = 1.0f;
		DenoiseSigmaRange = 0.12f;
		DenoiseSearchRadius = 3;
		DenoisePatchRadius = 1;
		break;
	case ERRFGIDenoisePreset::SmoothWavelet:
		bDenoise = true;
		DenoiseMethod = ERRFGIDenoiseMethod::Wavelet;
		DenoiseIterations = 4;
		DenoiseStrength = 1.0f;
		DenoiseWaveletThreshold = 0.07f;
		break;
	default:
		break;
	}
}

#if WITH_EDITOR
void URRFGISettings::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	const FName Name = PropertyChangedEvent.GetPropertyName();
	if (Name == GET_MEMBER_NAME_CHECKED(URRFGISettings, DenoisePreset))
	{
		ApplyDenoisePreset();
	}
	else if (Name == GET_MEMBER_NAME_CHECKED(URRFGISettings, DenoiseMethod)
		|| Name == GET_MEMBER_NAME_CHECKED(URRFGISettings, DenoiseIterations)
		|| Name == GET_MEMBER_NAME_CHECKED(URRFGISettings, DenoiseStrength)
		|| Name == GET_MEMBER_NAME_CHECKED(URRFGISettings, DenoiseSigmaSpatial)
		|| Name == GET_MEMBER_NAME_CHECKED(URRFGISettings, DenoiseSigmaRange)
		|| Name == GET_MEMBER_NAME_CHECKED(URRFGISettings, DenoiseSearchRadius)
		|| Name == GET_MEMBER_NAME_CHECKED(URRFGISettings, DenoisePatchRadius)
		|| Name == GET_MEMBER_NAME_CHECKED(URRFGISettings, DenoiseWaveletThreshold))
	{
		DenoisePreset = ERRFGIDenoisePreset::Custom;
	}
}
#endif
