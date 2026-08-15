#include "RRFGIShaders.h"

IMPLEMENT_GLOBAL_SHADER(FRRFGIEvaluateCS, "/Plugin/RRFGI/Private/RRFGIEvaluate.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIContactCS, "/Plugin/RRFGI/Private/RRFGIContact.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGIDenoiseCS, "/Plugin/RRFGI/Private/RRFGIDenoise.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGITemporalCS, "/Plugin/RRFGI/Private/RRFGITemporal.usf", "MainCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FRRFGICompositePS, "/Plugin/RRFGI/Private/RRFGIComposite.usf", "MainPS", SF_Pixel);
