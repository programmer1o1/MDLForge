//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
//=====================================================================================//

#ifndef _MATH_PFNS_H_
#define _MATH_PFNS_H_

#pragma once

#include <math.h>

// The float versions (sinf, cosf, acosf...) give different last digits on
// different CPUs, even between Apple's own arm64 and x86_64 libraries. Rounding
// the double versions gives the same float on both, so anything that ends up in
// a compiled model goes through double.
inline void SinCos( float radians, float *RESTRICT sine, float *RESTRICT cosine )
{
	*sine = (float)sin( (double)radians );
	*cosine = (float)cos( (double)radians );
}

#ifndef FastRSqrt
#define FastRSqrt( x ) ( 1.0f / ::sqrtf( x ) )
#endif

#ifndef FastCos
#define FastCos ::cosf
#endif
#ifndef FastSqrt
#define FastSqrt ::sqrtf
#endif
#ifndef FastSinCos
#define FastSinCos ::SinCos
#endif
#ifndef FastRSqrtFast
#define FastRSqrtFast FastRSqrt
#endif

#endif // _MATH_PFNS_H_
