/* Select the Vita replacements for inline x87 on the ARM Mac.
 * Only math3d and model_anchor require the macro beyond x87.h. */
#define __vita__
#include "x87.h"
#ifndef VITA_MATH_UNIT
#undef __vita__
#endif
