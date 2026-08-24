// Copyright 2026 3DAW. All Rights Reserved.

#include "RRFGIShaders.h"

IMPLEMENT_GLOBAL_SHADER(FRRFGIEvaluateCS, "/Plugin/RRFGI/Private/RRFGIEvaluate.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIContactCS, "/Plugin/RRFGI/Private/RRFGIContact.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIDenoiseCS, "/Plugin/RRFGI/Private/RRFGIDenoise.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGICleanupCS, "/Plugin/RRFGI/Private/RRFGICleanup.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGITemporalCS, "/Plugin/RRFGI/Private/RRFGITemporal.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIScreenGICS, "/Plugin/RRFGI/Private/RRFGIScreenGI.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIScreenShadowCS, "/Plugin/RRFGI/Private/RRFGIScreenShadow.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGICompositePS, "/Plugin/RRFGI/Private/RRFGIComposite.usf", "MainPS", SF_Pixel);
IMPLEMENT_GLOBAL_SHADER(FRRFGIVoxelizeCS, "/Plugin/RRFGI/Private/RRFGIVoxelize.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIOccupancyMaskCS, "/Plugin/RRFGI/Private/RRFGIGpuMask.usf", "MaskCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIGpuBakeCS, "/Plugin/RRFGI/Private/RRFGIGpuBake.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIGpuPreviewCS, "/Plugin/RRFGI/Private/RRFGIGpuPreview.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIGpuDumpCS, "/Plugin/RRFGI/Private/RRFGIGpuDump.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIGpuPackCS, "/Plugin/RRFGI/Private/RRFGIGpuPack.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIGpuScatterCS, "/Plugin/RRFGI/Private/RRFGIGpuScatter.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIGpuBounceCS, "/Plugin/RRFGI/Private/RRFGIGpuBounce.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIGpuPropagateCS, "/Plugin/RRFGI/Private/RRFGIGpuPropagate.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIGpuBlurCS, "/Plugin/RRFGI/Private/RRFGIGpuBlur.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSRRBResidualCS, "/Plugin/RRFGI/Private/RRFGISRRBResidualCS.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSRRBClassifyCS, "/Plugin/RRFGI/Private/RRFGISRRBClassifyCS.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSRRBValidateCS, "/Plugin/RRFGI/Private/RRFGISRRBValidateCS.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FSRRBApplyCS, "/Plugin/RRFGI/Private/RRFGISRRBApply.usf", "MainCS", SF_Compute);
