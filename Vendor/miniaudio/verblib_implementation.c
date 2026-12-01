/*
Local implementation translation unit (not upstream; see VENDOR.md, "Reverb (M56)"). verblib, the Freeverb reverb upstream
ships in extras/nodes/ma_reverb_node/verblib.h, kept byte-identical at that path, is a single-file library whose
implementation is compiled in the one file that defines VERBLIB_IMPLEMENTATION before including it, as the header's
"USAGE" section says. verblib_max_sample_rate_multiplier, which sizes the verblib struct's arrays, keeps its default (4)
here and in every file that includes the header.
*/

#define VERBLIB_IMPLEMENTATION
#include "extras/nodes/ma_reverb_node/verblib.h"
