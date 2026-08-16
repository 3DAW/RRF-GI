// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIShaders.h"

IMPLEMENT_GLOBAL_SHADER(FRRFGIEvaluateCS, "/Plugin/RRFGI/Private/RRFGIEvaluate.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIContactCS, "/Plugin/RRFGI/Private/RRFGIContact.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIDenoiseCS, "/Plugin/RRFGI/Private/RRFGIDenoise.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGICleanupCS, "/Plugin/RRFGI/Private/RRFGICleanup.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGITemporalCS, "/Plugin/RRFGI/Private/RRFGITemporal.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIScreenGICS, "/Plugin/RRFGI/Private/RRFGIScreenGI.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGICompositePS, "/Plugin/RRFGI/Private/RRFGIComposite.usf", "MainPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FRRFGIVoxelizeCS, "/Plugin/RRFGI/Private/RRFGIVoxelize.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIGpuBakeCS, "/Plugin/RRFGI/Private/RRFGIGpuBake.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIGpuPreviewCS, "/Plugin/RRFGI/Private/RRFGIGpuPreview.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIGpuPackCS, "/Plugin/RRFGI/Private/RRFGIGpuPack.usf", "MainCS", SF_Compute);
