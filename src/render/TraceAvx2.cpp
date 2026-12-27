// SPDX-License-Identifier: GPL-3.0-or-later
#if defined(__x86_64__) || defined(_M_X64) // a universal build also compiles it for Apple's processors
#define OMC_AVX2
#include "Trace.cpp"
#endif
