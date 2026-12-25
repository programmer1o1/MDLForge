#include "cphyscollide.h"

// Turn off Valve's min/max macros before using std::min/std::max (see
// tier0/valve_minmax_on.h). Required for MSVC builds to compile.
#include "tier0/valve_minmax_off.h"

#include <algorithm>
#include <cmath>

namespace mdlforge_vphysics
{

CPhysCollide_Impl::~CPhysCollide_Impl()
{
	for ( CPhysConvex_Impl *c : convexes )
		delete c;
}

void CPhysCollide_Impl::RecomputeUnionAABB()
{
	if ( convexes.empty() )
	{
		aabbMin.Init();
		aabbMax.Init();
		return;
	}
	aabbMin = convexes[0]->aabbMin;
	aabbMax = convexes[0]->aabbMax;
	for ( size_t i = 1; i < convexes.size(); ++i )
	{
		const Vector &mn = convexes[i]->aabbMin;
		const Vector &mx = convexes[i]->aabbMax;
		aabbMin.x = std::min( aabbMin.x, mn.x );
		aabbMin.y = std::min( aabbMin.y, mn.y );
		aabbMin.z = std::min( aabbMin.z, mn.z );
		aabbMax.x = std::max( aabbMax.x, mx.x );
		aabbMax.y = std::max( aabbMax.y, mx.y );
		aabbMax.z = std::max( aabbMax.z, mx.z );
	}
}

void CPhysCollide_Impl::RecomputeMassCenter()
{
	// Volume-weighted centroid across all convexes. Each convex has its true
	// centroid pre-computed via tetrahedral decomposition in
	// CPhysConvex_Impl::RecomputeDerived. Using the AABB center here instead
	// would drift on asymmetric hulls and cause the engine to seat the rigid
	// body at a visibly wrong offset from its bone. Calls to
	// CollideSetMassCenter still override this when $masscenter is set in QC.
	float totalVol = 0.0f;
	Vector accum( 0.0f, 0.0f, 0.0f );
	for ( const CPhysConvex_Impl *c : convexes )
	{
		accum   += c->centroid * c->volume;
		totalVol += c->volume;
	}
	if ( totalVol > 0.0f )
		massCenter = accum / totalVol;
	else
		massCenter = 0.5f * ( aabbMin + aabbMax );
}

void CPhysCollide_Impl::RecomputeInertia()
{
	// Second moments of the whole solid about its center of mass: each hull's
	// own moments, plus the squared distance from its centroid to the shared
	// center (parallel axis theorem).
	double totalVol = 0.0;
	double m[3] = { 0.0, 0.0, 0.0 };
	for ( const CPhysConvex_Impl *c : convexes )
	{
		for ( int k = 0; k < 3; ++k )
		{
			const double d = (double) c->centroid[k] - massCenter[k];
			m[k] += c->volume * ( c->secondMoments[k] + d * d );
		}
		totalVol += c->volume;
	}
	if ( totalVol <= 0.0 )
		return;
	for ( double &v : m )
		v /= totalVol;

	// The textbook moment about X is my + mz, but Valve's shipped .phy files
	// hold sqrt(my*my + mz*mz), up to 1.41x smaller. Checked on 25 shipped
	// solids: 21 agree to 0.1%, the rest differ on one second moment only.
	// The engine is used to those values, so write the same thing.
	const double kMin = 1e-6;   // flat hulls must not end up with zero inertia
	inertia.x = static_cast<float>( std::max( std::hypot( m[1], m[2] ), kMin ) );
	inertia.y = static_cast<float>( std::max( std::hypot( m[0], m[2] ), kMin ) );
	inertia.z = static_cast<float>( std::max( std::hypot( m[0], m[1] ), kMin ) );
}

CPhysCollide_Impl *CPhysCollide_Impl::Build( CPhysConvex_Impl **convex, int count )
{
	if ( convex == nullptr || count <= 0 )
		return nullptr;

	auto *out = new CPhysCollide_Impl();
	out->convexes.reserve( count );
	for ( int i = 0; i < count; ++i )
	{
		if ( convex[i] != nullptr )
			out->convexes.push_back( convex[i] );
	}
	if ( out->convexes.empty() )
	{
		delete out;
		return nullptr;
	}
	out->RecomputeUnionAABB();
	out->RecomputeMassCenter();
	out->RecomputeInertia();
	return out;
}

} // namespace mdlforge_vphysics
