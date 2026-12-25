// The SSE intrinsics this project uses, on any CPU.
//
// On x86 this is just the compiler's own headers. On 64-bit ARM it implements
// the same names on NEON, so the math code above it needs no second version
// and both builds compile the same models to the same bytes.

#ifndef MATHLIB_SSE_COMPAT_H
#define MATHLIB_SSE_COMPAT_H

#if !defined( __aarch64__ ) && !defined( _M_ARM64 )

#include <xmmintrin.h>
#include <emmintrin.h>

#else

#include <arm_neon.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

typedef float32x4_t __m128;
typedef int32x4_t   __m128i;

namespace sse_compat
{

inline uint32_t FloatBits( float f )     { uint32_t u; memcpy( &u, &f, sizeof( u ) ); return u; }
inline float    BitsFloat( uint32_t u )  { float f; memcpy( &f, &u, sizeof( f ) ); return f; }
inline uint32x4_t Bits( __m128 v )       { return vreinterpretq_u32_f32( v ); }
inline __m128     Floats( uint32x4_t v ) { return vreinterpretq_f32_u32( v ); }

// RSQRTSS and RCPSS are low-precision estimates, and VectorNormalize is built
// on the first one, so its exact bits reach the compiled model. NEON's own
// estimates are different numbers. Intel's are constant over runs of
// 2^stepBits floats: the true result at the middle of the run, rounded to 12
// mantissa bits. Compared with x86 code (under Rosetta) for every float.
inline float RoundEstimate( double v )
{
	// Round once, straight from double: going through float first gets some
	// near-halfway values wrong.
	uint64_t u;
	memcpy( &u, &v, sizeof( u ) );
	u = ( u + ( 1ull << 39 ) ) & ~( ( 1ull << 40 ) - 1 );
	memcpy( &v, &u, sizeof( v ) );
	return (float)v;
}

inline float MidpointOfRun( float x, int stepBits )
{
	const uint32_t step = 1u << stepBits;
	return BitsFloat( ( FloatBits( x ) & ~( step - 1 ) ) | ( step >> 1 ) );
}

inline float RSqrtEstimate( float x )
{
	const uint32_t magnitude = FloatBits( x ) & 0x7FFFFFFFu, sign = FloatBits( x ) & 0x80000000u;
	if ( magnitude > 0x7F800000u )
		return x + x;                                  // NaN
	if ( magnitude < 0x00800000u )
		return BitsFloat( sign | 0x7F800000u );        // zero and denormals
	if ( sign )
		return BitsFloat( 0xFFC00000u );
	if ( magnitude == 0x7F800000u )
		return 0.0f;
	return RoundEstimate( 1.0 / sqrt( (double)MidpointOfRun( x, 13 ) ) );
}

inline float RcpEstimate( float x )
{
	const uint32_t magnitude = FloatBits( x ) & 0x7FFFFFFFu, sign = FloatBits( x ) & 0x80000000u;
	if ( magnitude > 0x7F800000u )
		return x + x;                                  // NaN
	if ( magnitude < 0x00800000u )
		return BitsFloat( sign | 0x7F800000u );        // zero and denormals
	const double v = 1.0 / (double)MidpointOfRun( x, 12 );
	if ( magnitude == 0x7F800000u || fabs( v ) < 1.17549435e-38 )
		return BitsFloat( sign );                      // results never go denormal
	return RoundEstimate( v );
}

} // namespace sse_compat

// ---- Load, store, set -------------------------------------------------------

inline __m128 _mm_setzero_ps()                      { return vdupq_n_f32( 0.0f ); }
inline __m128 _mm_set1_ps( float f )                { return vdupq_n_f32( f ); }
inline __m128 _mm_set_ss( float f )                 { return vsetq_lane_f32( f, vdupq_n_f32( 0.0f ), 0 ); }
inline __m128 _mm_load_ss( const float *p )         { return _mm_set_ss( *p ); }
inline __m128 _mm_load_ps( const float *p )         { return vld1q_f32( p ); }
inline __m128 _mm_loadu_ps( const float *p )        { return vld1q_f32( p ); }
inline void   _mm_store_ss( float *p, __m128 a )    { *p = vgetq_lane_f32( a, 0 ); }
inline void   _mm_store_ps( float *p, __m128 a )    { vst1q_f32( p, a ); }
inline void   _mm_storeu_ps( float *p, __m128 a )   { vst1q_f32( p, a ); }

inline __m128i _mm_load_si128( const __m128i *p )       { return vld1q_s32( (const int32_t *)p ); }
inline __m128i _mm_loadu_si128( const __m128i *p )      { return vld1q_s32( (const int32_t *)p ); }
inline void    _mm_store_si128( __m128i *p, __m128i a )  { vst1q_s32( (int32_t *)p, a ); }
inline void    _mm_storeu_si128( __m128i *p, __m128i a ) { vst1q_s32( (int32_t *)p, a ); }

// ---- Arithmetic -------------------------------------------------------------

inline __m128 _mm_add_ps( __m128 a, __m128 b )  { return vaddq_f32( a, b ); }
inline __m128 _mm_sub_ps( __m128 a, __m128 b )  { return vsubq_f32( a, b ); }
inline __m128 _mm_mul_ps( __m128 a, __m128 b )  { return vmulq_f32( a, b ); }
inline __m128 _mm_div_ps( __m128 a, __m128 b )  { return vdivq_f32( a, b ); }
inline __m128 _mm_sqrt_ps( __m128 a )           { return vsqrtq_f32( a ); }

// SSE returns the second operand when either is NaN or both are zero; NEON's
// own min and max do not.
inline __m128 _mm_min_ps( __m128 a, __m128 b )  { return vbslq_f32( vcltq_f32( a, b ), a, b ); }
inline __m128 _mm_max_ps( __m128 a, __m128 b )  { return vbslq_f32( vcgtq_f32( a, b ), a, b ); }

inline __m128 _mm_rsqrt_ps( __m128 a )
{
	float f[4];
	vst1q_f32( f, a );
	for ( float &v : f )
		v = sse_compat::RSqrtEstimate( v );
	return vld1q_f32( f );
}

inline __m128 _mm_rcp_ps( __m128 a )
{
	float f[4];
	vst1q_f32( f, a );
	for ( float &v : f )
		v = sse_compat::RcpEstimate( v );
	return vld1q_f32( f );
}

// The _ss forms work on the first float and pass the rest of `a` through.
inline __m128 _mm_sub_ss( __m128 a, __m128 b )  { return vsetq_lane_f32( vgetq_lane_f32( a, 0 ) - vgetq_lane_f32( b, 0 ), a, 0 ); }
inline __m128 _mm_mul_ss( __m128 a, __m128 b )  { return vsetq_lane_f32( vgetq_lane_f32( a, 0 ) * vgetq_lane_f32( b, 0 ), a, 0 ); }
inline __m128 _mm_min_ss( __m128 a, __m128 b )  { return vsetq_lane_f32( vgetq_lane_f32( _mm_min_ps( a, b ), 0 ), a, 0 ); }
inline __m128 _mm_max_ss( __m128 a, __m128 b )  { return vsetq_lane_f32( vgetq_lane_f32( _mm_max_ps( a, b ), 0 ), a, 0 ); }
inline __m128 _mm_rsqrt_ss( __m128 a )          { return vsetq_lane_f32( sse_compat::RSqrtEstimate( vgetq_lane_f32( a, 0 ) ), a, 0 ); }
inline __m128 _mm_rcp_ss( __m128 a )            { return vsetq_lane_f32( sse_compat::RcpEstimate( vgetq_lane_f32( a, 0 ) ), a, 0 ); }

// ---- Conversion and scalar compare ------------------------------------------

// Rounds to nearest even. SSE answers INT_MIN for anything that does not fit.
inline int _mm_cvtss_si32( __m128 a )
{
	const float f = vgetq_lane_f32( a, 0 );
	return ( f >= -2147483648.0f && f < 2147483648.0f ) ? vcvtns_s32_f32( f ) : INT32_MIN;
}

inline __m128 _mm_cvtepi32_ps( __m128i a )      { return vcvtq_f32_s32( a ); }
inline __m128 _mm_cvt_si2ss( __m128 a, int i )  { return vsetq_lane_f32( (float)i, a, 0 ); }
inline int    _mm_comilt_ss( __m128 a, __m128 b ) { return vgetq_lane_f32( a, 0 ) < vgetq_lane_f32( b, 0 ); }
inline int    _mm_comigt_ss( __m128 a, __m128 b ) { return vgetq_lane_f32( a, 0 ) > vgetq_lane_f32( b, 0 ); }

// ---- Bitwise and compare masks ----------------------------------------------

inline __m128 _mm_and_ps( __m128 a, __m128 b )    { return sse_compat::Floats( vandq_u32( sse_compat::Bits( a ), sse_compat::Bits( b ) ) ); }
inline __m128 _mm_or_ps( __m128 a, __m128 b )     { return sse_compat::Floats( vorrq_u32( sse_compat::Bits( a ), sse_compat::Bits( b ) ) ); }
inline __m128 _mm_xor_ps( __m128 a, __m128 b )    { return sse_compat::Floats( veorq_u32( sse_compat::Bits( a ), sse_compat::Bits( b ) ) ); }
inline __m128 _mm_andnot_ps( __m128 a, __m128 b ) { return sse_compat::Floats( vbicq_u32( sse_compat::Bits( b ), sse_compat::Bits( a ) ) ); }

inline __m128 _mm_cmpeq_ps( __m128 a, __m128 b )  { return sse_compat::Floats( vceqq_f32( a, b ) ); }
inline __m128 _mm_cmplt_ps( __m128 a, __m128 b )  { return sse_compat::Floats( vcltq_f32( a, b ) ); }
inline __m128 _mm_cmple_ps( __m128 a, __m128 b )  { return sse_compat::Floats( vcleq_f32( a, b ) ); }
inline __m128 _mm_cmpgt_ps( __m128 a, __m128 b )  { return sse_compat::Floats( vcgtq_f32( a, b ) ); }
inline __m128 _mm_cmpge_ps( __m128 a, __m128 b )  { return sse_compat::Floats( vcgeq_f32( a, b ) ); }

inline int _mm_movemask_ps( __m128 a )
{
	uint32_t u[4];
	vst1q_u32( u, sse_compat::Bits( a ) );
	return (int)( ( u[0] >> 31 ) | ( ( u[1] >> 31 ) << 1 ) | ( ( u[2] >> 31 ) << 2 ) | ( ( u[3] >> 31 ) << 3 ) );
}

// ---- Shuffles ---------------------------------------------------------------

#define _MM_SHUFFLE( z, y, x, w ) ( ( ( z ) << 6 ) | ( ( y ) << 4 ) | ( ( x ) << 2 ) | ( w ) )

inline __m128 _mm_shuffle_ps( __m128 a, __m128 b, unsigned imm )
{
	float fa[4], fb[4];
	vst1q_f32( fa, a );
	vst1q_f32( fb, b );
	const float r[4] = { fa[ imm & 3 ], fa[ ( imm >> 2 ) & 3 ], fb[ ( imm >> 4 ) & 3 ], fb[ ( imm >> 6 ) & 3 ] };
	return vld1q_f32( r );
}

#define _MM_TRANSPOSE4_PS( r0, r1, r2, r3 )                                   \
	do                                                                        \
	{                                                                         \
		const float32x4x2_t t01 = vtrnq_f32( ( r0 ), ( r1 ) );                \
		const float32x4x2_t t23 = vtrnq_f32( ( r2 ), ( r3 ) );                \
		( r0 ) = vcombine_f32( vget_low_f32( t01.val[0] ), vget_low_f32( t23.val[0] ) );   \
		( r1 ) = vcombine_f32( vget_low_f32( t01.val[1] ), vget_low_f32( t23.val[1] ) );   \
		( r2 ) = vcombine_f32( vget_high_f32( t01.val[0] ), vget_high_f32( t23.val[0] ) ); \
		( r3 ) = vcombine_f32( vget_high_f32( t01.val[1] ), vget_high_f32( t23.val[1] ) ); \
	} while ( 0 )

#endif // ARM

#endif // MATHLIB_SSE_COMPAT_H
