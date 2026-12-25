// Phase 4f: assert IVP structural invariants on real .phy files.
//
// phase4d checks our writer is self-consistent. This one checks our
// *understanding of the format* against files we did not write — point it
// at Valve's shipped .phy assets and every invariant our serializer relies
// on has to hold there too. Same binary works on our own output, so it
// doubles as an output validator when no reference assets are available.
//
// With no arguments it round-trips a .phy through our own serializer and
// validates that; pass a directory of reference .phy files to validate those
// as well (see MDLFORGE_PHY_REFERENCE_DIR).
//
// usage: phase4f_conformance <libvphysics> [file.phy|dir ...]

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "test_dl.h"

#if defined( _WIN32 )
	#ifndef WIN32_LEAN_AND_MEAN
	#  define WIN32_LEAN_AND_MEAN
	#endif
	#ifndef NOMINMAX
	#  define NOMINMAX
	#endif
	#include <windows.h>
#else
	#include <dirent.h>
	#include <sys/stat.h>
#endif

#pragma pack(push, 1)
struct PhyHeader          { int32_t size, id, solidCount, checksum; };
struct CompactSurfaceHdr  { uint32_t vphysicsID; int16_t version, modelType; int32_t surfaceSize; float dragAxisAreas[3]; int32_t axisMapSize; };
struct IVPCompactSurface  { float massCenter[3], rotInertia[3], upperLimitRadius; uint32_t maxDevAndByteSize; int32_t offsetLedgetreeRoot, unused[3]; };
struct IVPCompactLedgeNode{ int32_t offsetRight, offsetLedge; float center[3], radius; uint8_t box[3], pad; };
struct IVPCompactLedge    { int32_t cPointOffset, backref; uint32_t flags; uint16_t nTriangles; int16_t unknown; };
struct IVPCompactTriangle { uint32_t triHeader, edges[3]; };
#pragma pack(pop)

static_assert( sizeof( CompactSurfaceHdr )   == 28, "hdr size" );
static_assert( sizeof( IVPCompactSurface )   == 48, "surf size" );
static_assert( sizeof( IVPCompactLedgeNode ) == 28, "node size" );
static_assert( sizeof( IVPCompactLedge )     == 16, "ledge size" );
static_assert( sizeof( IVPCompactTriangle )  == 16, "tri size" );

static constexpr uint32_t kVPHY = 'V' | ( 'P' << 8 ) | ( 'H' << 16 ) | ( 'Y' << 24 );
static constexpr uint32_t kIVPS = 'I' | ( 'V' << 8 ) | ( 'P' << 16 ) | ( 'S' << 24 );

static int g_failures = 0;
static const char *g_file = "";

#define CHECK( cond, ... ) do { \
	if ( !(cond) ) { \
		std::fprintf( stderr, "FAIL %s: ", g_file ); \
		std::fprintf( stderr, __VA_ARGS__ ); \
		std::fprintf( stderr, "  [%s:%d]\n", __FILE__, __LINE__ ); \
		++g_failures; \
	} \
} while ( 0 )

static bool Finite3( const float v[3] )
{
	return std::isfinite( v[0] ) && std::isfinite( v[1] ) && std::isfinite( v[2] );
}

// Walk the ledgetree, checking every node and leaf ledge stays inside the
// compact surface. Returns leaf count; -1 if the tree is malformed.
static int WalkTree( const uint8_t *surfBase, const uint8_t *surfEnd,
                     const IVPCompactLedgeNode *node, int depth,
                     int &tris, int &maxLedgeEnd )
{
	if ( depth > 64 ) { CHECK( false, "ledgetree deeper than 64 — cycle?" ); return -1; }

	const uint8_t *np = reinterpret_cast<const uint8_t *>( node );
	if ( np < surfBase || np + sizeof( IVPCompactLedgeNode ) > surfEnd )
	{
		CHECK( false, "node at +%ld outside surface", (long)( np - surfBase ) );
		return -1;
	}
	CHECK( std::isfinite( node->radius ) && node->radius >= 0.0f,
	       "node at +%ld has radius %f", (long)( np - surfBase ), node->radius );
	CHECK( Finite3( node->center ), "node at +%ld has non-finite center", (long)( np - surfBase ) );

	if ( node->offsetRight != 0 )
	{
		// Interior: left child is implicit at +sizeof(node), right is explicit.
		const auto *left  = reinterpret_cast<const IVPCompactLedgeNode *>( np + sizeof( IVPCompactLedgeNode ) );
		const auto *right = reinterpret_cast<const IVPCompactLedgeNode *>( np + node->offsetRight );
		CHECK( node->offsetRight > 0 && ( node->offsetRight % (int)sizeof( IVPCompactLedgeNode ) ) == 0,
		       "node at +%ld offsetRight=%d not a positive node-stride multiple",
		       (long)( np - surfBase ), node->offsetRight );
		const int l = WalkTree( surfBase, surfEnd, left,  depth + 1, tris, maxLedgeEnd );
		const int r = WalkTree( surfBase, surfEnd, right, depth + 1, tris, maxLedgeEnd );
		return ( l < 0 || r < 0 ) ? -1 : l + r;
	}

	// Leaf: offsetLedge is a signed byte offset from the node to its ledge.
	const uint8_t *lp = np + node->offsetLedge;
	if ( lp < surfBase || lp + sizeof( IVPCompactLedge ) > surfEnd )
	{
		CHECK( false, "leaf at +%ld points to ledge outside surface (offsetLedge=%d)",
		       (long)( np - surfBase ), node->offsetLedge );
		return -1;
	}
	CHECK( ( ( lp - surfBase ) % 16 ) == 0, "ledge at +%ld not 16-byte aligned", (long)( lp - surfBase ) );

	const auto *ledge = reinterpret_cast<const IVPCompactLedge *>( lp );
	CHECK( ledge->nTriangles > 0, "ledge at +%ld has 0 triangles", (long)( lp - surfBase ) );
	CHECK( ( ledge->flags & 0x3 ) == 0, "ledge at +%ld: has_children_flag set on a leaf", (long)( lp - surfBase ) );
	CHECK( ( ( ledge->flags >> 2 ) & 0x3 ) == 1, "ledge at +%ld: is_compact_flag != 1", (long)( lp - surfBase ) );
	const uint32_t sizeDiv16 = ledge->flags >> 8;
	CHECK( sizeDiv16 > 0, "ledge at +%ld: size_div_16 == 0", (long)( lp - surfBase ) );
	tris += ledge->nTriangles;

	// Triangle block sits immediately after the ledge header.
	const uint8_t *triEnd = lp + sizeof( IVPCompactLedge ) + (size_t)ledge->nTriangles * sizeof( IVPCompactTriangle );
	CHECK( triEnd <= surfEnd, "ledge at +%ld: %u triangles overrun the surface",
	       (long)( lp - surfBase ), ledge->nTriangles );
	if ( triEnd > surfEnd ) return -1;

	// Points are reached through cPointOffset, relative to the ledge.
	const uint8_t *pts = lp + ledge->cPointOffset;
	CHECK( pts >= surfBase && pts < surfEnd, "ledge at +%ld: cPointOffset=%d leaves the surface",
	       (long)( lp - surfBase ), ledge->cPointOffset );
	CHECK( ( ledge->cPointOffset % 16 ) == 0, "ledge at +%ld: cPointOffset=%d not 16-byte aligned",
	       (long)( lp - surfBase ), ledge->cPointOffset );
	if ( pts < surfBase || pts >= surfEnd ) return -1;

	// Every triangle's three point indices must land inside the surface.
	const auto *tri = reinterpret_cast<const IVPCompactTriangle *>( lp + sizeof( IVPCompactLedge ) );
	int maxIdx = -1;
	for ( uint16_t t = 0; t < ledge->nTriangles; ++t )
		for ( int e = 0; e < 3; ++e )
		{
			const int pi = (int)( tri[t].edges[e] & 0xFFFF );
			if ( pi > maxIdx ) maxIdx = pi;
		}
	const uint8_t *ptEnd = pts + (size_t)( maxIdx + 1 ) * 16;
	CHECK( ptEnd <= surfEnd, "ledge at +%ld: point index %d reaches past the surface",
	       (long)( lp - surfBase ), maxIdx );
	if ( (int)( ptEnd - surfBase ) > maxLedgeEnd ) maxLedgeEnd = (int)( ptEnd - surfBase );

	return 1;
}

static void CheckFile( const std::string &path )
{
	g_file = path.c_str();

	FILE *f = std::fopen( path.c_str(), "rb" );
	if ( !f ) { CHECK( false, "cannot open" ); return; }
	std::fseek( f, 0, SEEK_END );
	const long sz = std::ftell( f );
	std::fseek( f, 0, SEEK_SET );
	std::vector<uint8_t> bytes( (size_t)( sz > 0 ? sz : 0 ) );
	const size_t got = bytes.empty() ? 0 : std::fread( bytes.data(), 1, bytes.size(), f );
	std::fclose( f );
	if ( got != bytes.size() || sz < (long)sizeof( PhyHeader ) ) { CHECK( false, "short read / truncated file" ); return; }

	const PhyHeader *phy = reinterpret_cast<const PhyHeader *>( bytes.data() );
	CHECK( phy->size == (int32_t)sizeof( PhyHeader ), "phyheader.size=%d, expected 16", phy->size );
	CHECK( phy->id == 0, "phyheader.id=%d, expected 0", phy->id );
	CHECK( phy->solidCount >= 1, "phyheader.solidCount=%d", phy->solidCount );
	if ( phy->size != 16 || phy->solidCount < 1 ) return;

	const uint8_t *cursor = bytes.data() + phy->size;
	const uint8_t *fileEnd = bytes.data() + sz;
	int totalSolids = 0, totalLedges = 0, totalTris = 0;
	uint8_t minMaxDev = 255, maxMaxDev = 0;

	for ( int s = 0; s < phy->solidCount; ++s )
	{
		if ( cursor + 4 > fileEnd ) { CHECK( false, "solid %d: size field past EOF", s ); return; }
		int32_t solidSize;
		std::memcpy( &solidSize, cursor, 4 );
		cursor += 4;

		CHECK( solidSize > (int32_t)sizeof( CompactSurfaceHdr ), "solid %d: solidSize=%d too small", s, solidSize );
		if ( cursor + solidSize > fileEnd ) { CHECK( false, "solid %d: %d bytes overrun EOF", s, solidSize ); return; }

		const uint8_t *solid = cursor;
		cursor += solidSize;
		++totalSolids;

		const auto *hdr = reinterpret_cast<const CompactSurfaceHdr *>( solid );
		CHECK( hdr->vphysicsID == kVPHY, "solid %d: id 0x%08x, expected \"VPHY\"", s, hdr->vphysicsID );
		CHECK( hdr->version == 0x100, "solid %d: version 0x%x, expected 0x100", s, hdr->version );
		CHECK( hdr->modelType == 0, "solid %d: modelType %d, expected 0", s, hdr->modelType );
		CHECK( hdr->axisMapSize == 0, "solid %d: axisMapSize %d, expected 0", s, hdr->axisMapSize );
		CHECK( hdr->surfaceSize == solidSize - (int32_t)sizeof( CompactSurfaceHdr ),
		       "solid %d: surfaceSize=%d, expected %d", s, hdr->surfaceSize,
		       solidSize - (int32_t)sizeof( CompactSurfaceHdr ) );
		CHECK( Finite3( hdr->dragAxisAreas ), "solid %d: non-finite dragAxisAreas", s );
		if ( hdr->surfaceSize <= 0 || hdr->surfaceSize > solidSize ) continue;

		const uint8_t *surfBase = solid + sizeof( CompactSurfaceHdr );
		const uint8_t *surfEnd  = surfBase + hdr->surfaceSize;
		const auto *surf = reinterpret_cast<const IVPCompactSurface *>( surfBase );

		uint32_t ivps;
		std::memcpy( &ivps, &surf->unused[2], 4 );
		CHECK( ivps == kIVPS, "solid %d: unused[2] 0x%08x, expected \"IVPS\"", s, ivps );

		const uint32_t byteSize = ( surf->maxDevAndByteSize >> 8 ) & 0x00FFFFFFu;
		const uint8_t  maxDev   = (uint8_t)( surf->maxDevAndByteSize & 0xFFu );
		CHECK( byteSize == (uint32_t)hdr->surfaceSize,
		       "solid %d: packed byteSize=%u disagrees with surfaceSize=%d", s, byteSize, hdr->surfaceSize );
		if ( maxDev < minMaxDev ) minMaxDev = maxDev;
		if ( maxDev > maxMaxDev ) maxMaxDev = maxDev;

		CHECK( Finite3( surf->massCenter ), "solid %d: non-finite massCenter", s );
		CHECK( Finite3( surf->rotInertia ), "solid %d: non-finite rotInertia", s );
		CHECK( surf->rotInertia[0] > 0.0f && surf->rotInertia[1] > 0.0f && surf->rotInertia[2] > 0.0f,
		       "solid %d: rotInertia (%f,%f,%f) must be positive",
		       s, surf->rotInertia[0], surf->rotInertia[1], surf->rotInertia[2] );
		CHECK( std::isfinite( surf->upperLimitRadius ) && surf->upperLimitRadius > 0.0f,
		       "solid %d: upperLimitRadius=%f", s, surf->upperLimitRadius );

		CHECK( surf->offsetLedgetreeRoot > 0 && surf->offsetLedgetreeRoot < hdr->surfaceSize,
		       "solid %d: offsetLedgetreeRoot=%d out of [0,%d)", s, surf->offsetLedgetreeRoot, hdr->surfaceSize );
		if ( surf->offsetLedgetreeRoot <= 0 || surf->offsetLedgetreeRoot >= hdr->surfaceSize ) continue;

		int tris = 0, maxLedgeEnd = 0;
		const auto *root = reinterpret_cast<const IVPCompactLedgeNode *>( surfBase + surf->offsetLedgetreeRoot );
		const int leaves = WalkTree( surfBase, surfEnd, root, 0, tris, maxLedgeEnd );
		CHECK( leaves > 0, "solid %d: ledgetree produced no valid leaves", s );
		if ( leaves > 0 ) { totalLedges += leaves; totalTris += tris; }

		// Ledges (and their points) must all sit below the tree — that is the
		// layout invariant the 16-byte point alignment depends on.
		CHECK( maxLedgeEnd <= surf->offsetLedgetreeRoot,
		       "solid %d: ledge data ends at +%d, overlapping ledgetree root at +%d",
		       s, maxLedgeEnd, surf->offsetLedgetreeRoot );
	}

	// Anything left over is the KV1 text block. studiomdl writes it as plain
	// text plus a single NUL terminator (collisionmodel.cpp), and every
	// shipped Valve .phy follows the same convention.
	long tail = fileEnd - cursor;
	if ( tail > 0 )
	{
		CHECK( cursor[tail - 1] == 0, "trailing KV1 block is not NUL-terminated" );
		long bad = -1;
		for ( long i = 0; i + 1 < tail; ++i )
		{
			const uint8_t c = cursor[i];
			if ( c != '\n' && c != '\r' && c != '\t' && ( c < 0x20 || c > 0x7E ) ) { bad = i; break; }
		}
		CHECK( bad < 0, "trailing %ld-byte KV1 block has a non-text byte at +%ld", tail, bad );
	}

	std::printf( "  ok  %-38s %2d solids, %3d ledges, %5d tris, maxDev %u..%u, %ld-byte tail\n",
	             path.c_str(), totalSolids, totalLedges, totalTris,
	             (unsigned)minMaxDev, (unsigned)maxMaxDev, tail > 0 ? tail : 0 );
}

static bool EndsWithPhy( const std::string &s )
{
	return s.size() > 4 && s.compare( s.size() - 4, 4, ".phy" ) == 0;
}

static void CollectDir( const std::string &dir, std::vector<std::string> &out )
{
#if defined( _WIN32 )
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA( ( dir + "\\*.phy" ).c_str(), &fd );
	if ( h == INVALID_HANDLE_VALUE ) return;
	do { out.push_back( dir + "\\" + fd.cFileName ); } while ( FindNextFileA( h, &fd ) );
	FindClose( h );
#else
	DIR *d = opendir( dir.c_str() );
	if ( !d ) return;
	while ( struct dirent *e = readdir( d ) )
	{
		std::string name( e->d_name );
		if ( EndsWithPhy( name ) ) out.push_back( dir + "/" + name );
	}
	closedir( d );
#endif
}

static bool IsDir( const std::string &p )
{
#if defined( _WIN32 )
	const DWORD a = GetFileAttributesA( p.c_str() );
	return a != INVALID_FILE_ATTRIBUTES && ( a & FILE_ATTRIBUTE_DIRECTORY );
#else
	struct stat st;
	return stat( p.c_str(), &st ) == 0 && S_ISDIR( st.st_mode );
#endif
}

// --- Generating a .phy through our own serializer -------------------------
//
// Minimum vtable prefix of IPhysicsCollision (mirrors phase4d_serialize).
struct Vec3 { float x, y, z; };
class CPhysConvex;
class CPhysCollide;

class IPhysicsCollisionMin
{
public:
	virtual ~IPhysicsCollisionMin() {}
	virtual CPhysConvex  *ConvexFromVerts( Vec3 **, int ) = 0;
	virtual CPhysConvex  *ConvexFromPlanes( float *, int, float ) = 0;
	virtual float         ConvexVolume( CPhysConvex * ) = 0;
	virtual CPhysCollide *ConvertConvexToCollide( CPhysConvex **, int ) = 0;
	virtual float         ConvexSurfaceArea( CPhysConvex * ) = 0;
	virtual void          SetConvexGameData( CPhysConvex *, unsigned int ) = 0;
	virtual void          ConvexFree( CPhysConvex * ) = 0;
	virtual void         *PolysoupCreate() = 0;
	virtual void          PolysoupDestroy( void * ) = 0;
	virtual void          PolysoupAddTriangle( void *, const Vec3 &, const Vec3 &, const Vec3 &, int ) = 0;
	virtual CPhysCollide *ConvertPolysoupToCollide( void *, bool ) = 0;
	virtual int           CollideSize( CPhysCollide * ) = 0;
	virtual int           CollideWrite( char *, CPhysCollide * ) = 0;
};

typedef void *( *CreateInterfaceFn )( const char *, int * );

static CPhysConvex *MakeBox( IPhysicsCollisionMin *coll, float ox, float oy, float oz, float s )
{
	Vec3 v[8] = {
		{ ox,     oy,     oz     }, { ox + s, oy,     oz     },
		{ ox + s, oy + s, oz     }, { ox,     oy + s, oz     },
		{ ox,     oy,     oz + s }, { ox + s, oy,     oz + s },
		{ ox + s, oy + s, oz + s }, { ox,     oy + s, oz + s },
	};
	Vec3 *p[8] = { v+0, v+1, v+2, v+3, v+4, v+5, v+6, v+7 };
	return coll->ConvexFromVerts( p, 8 );
}

// Assemble a complete .phy the way studiomdl does: phyheader_t, then each
// solid prefixed by its size, then the NUL-terminated KV1 text block.
static bool WriteOwnPhy( const char *lib, const std::string &path )
{
	void *h = TestDlOpen( lib );
	if ( !h ) { std::fprintf( stderr, "dlopen(%s): %s\n", lib, TestDlError() ); return false; }
	auto fn = reinterpret_cast<CreateInterfaceFn>( TestDlSym( h, "CreateInterface" ) );
	if ( !fn ) { std::fprintf( stderr, "no CreateInterface in %s\n", lib ); return false; }
	int rc = 0;
	auto *coll = reinterpret_cast<IPhysicsCollisionMin *>( fn( "VPhysicsCollision007", &rc ) );
	if ( !coll ) { std::fprintf( stderr, "VPhysicsCollision007 unavailable (rc=%d)\n", rc ); return false; }

	// Solid 0: one box. Solid 1: two disjoint boxes, exercising the concave
	// path where the ledgetree has real interior nodes.
	CPhysConvex *one[1] = { MakeBox( coll, 0, 0, 0, 16.0f ) };
	CPhysConvex *two[2] = { MakeBox( coll, -20, 0, 0, 8.0f ), MakeBox( coll, 20, 0, 0, 8.0f ) };
	if ( !one[0] || !two[0] || !two[1] ) { std::fprintf( stderr, "ConvexFromVerts failed\n" ); return false; }

	CPhysCollide *solids[2] = {
		coll->ConvertConvexToCollide( one, 1 ),
		coll->ConvertConvexToCollide( two, 2 ),
	};

	std::vector<uint8_t> out;
	const PhyHeader phy = { (int32_t)sizeof( PhyHeader ), 0, 2, 0 };
	out.insert( out.end(), (const uint8_t *)&phy, (const uint8_t *)&phy + sizeof( phy ) );

	for ( int i = 0; i < 2; ++i )
	{
		if ( !solids[i] ) { std::fprintf( stderr, "ConvertConvexToCollide failed for solid %d\n", i ); return false; }
		const int32_t sz = coll->CollideSize( solids[i] );
		if ( sz <= 0 ) { std::fprintf( stderr, "CollideSize=%d for solid %d\n", sz, i ); return false; }
		out.insert( out.end(), (const uint8_t *)&sz, (const uint8_t *)&sz + 4 );
		const size_t at = out.size();
		out.resize( at + sz );
		const int wrote = coll->CollideWrite( reinterpret_cast<char *>( out.data() + at ), solids[i] );
		if ( wrote != sz ) { std::fprintf( stderr, "CollideWrite wrote %d of %d\n", wrote, sz ); return false; }
	}

	static const char kv1[] =
		"solid {\n\"index\" \"0\"\n\"name\" \"box\"\n\"mass\" \"1.000000\"\n"
		"\"surfaceprop\" \"default\"\n}\n"
		"editparams {\n\"rootname\" \"\"\n\"totalmass\" \"1.000000\"\n\"concave\" \"1\"\n}\n";
	out.insert( out.end(), kv1, kv1 + sizeof( kv1 ) );  // sizeof includes the NUL

	FILE *f = std::fopen( path.c_str(), "wb" );
	if ( !f ) { std::perror( path.c_str() ); return false; }
	const bool ok = std::fwrite( out.data(), 1, out.size(), f ) == out.size();
	std::fclose( f );
	return ok;
}

int main( int argc, char **argv )
{
	if ( argc < 2 ) { std::fprintf( stderr, "usage: %s <libvphysics> [file.phy|dir ...]\n", argv[0] ); return 2; }

	// Always validate what our own serializer produces.
	const std::string ownPath = "phase4f_own_output.phy";
	if ( !WriteOwnPhy( argv[1], ownPath ) )
	{
		std::fprintf( stderr, "FAIL: could not generate a .phy through the module\n" );
		return 1;
	}

	std::vector<std::string> files{ ownPath };
	for ( int i = 2; i < argc; ++i )
	{
		const std::string arg( argv[i] );
		if ( IsDir( arg ) ) CollectDir( arg, files );
		else                files.push_back( arg );
	}

	std::printf( "phy conformance: %zu file(s)\n", files.size() );
	for ( const std::string &p : files )
		CheckFile( p );

	std::printf( "%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL", g_failures );
	return g_failures ? 1 : 0;
}
