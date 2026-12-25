// End-to-end tests: generate a small QC + SMD, run the real studiomdl binary
// on it, then parse the files it wrote. Nothing here links against studiomdl
// or vphysics, so the checks see exactly what a game engine would load.
//
// usage: e2e_compile <studiomdl> <work-dir> <test>   (tests: see kTests at the end)

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static int  g_failures = 0;
static bool g_skipped  = false;   // the test cannot run on this machine

#define CHECK( cond, ... ) do { \
	if ( !(cond) ) { \
		std::fprintf( stderr, "FAIL: " ); \
		std::fprintf( stderr, __VA_ARGS__ ); \
		std::fprintf( stderr, "  [%s:%d]\n", __FILE__, __LINE__ ); \
		++g_failures; \
	} \
} while ( 0 )

// --------------------------------------------------------------------------
// Files
// --------------------------------------------------------------------------

static bool WriteText( const fs::path &path, const std::string &text )
{
	FILE *f = std::fopen( path.string().c_str(), "wb" );
	if ( !f ) { CHECK( false, "cannot write %s", path.string().c_str() ); return false; }
	const bool ok = std::fwrite( text.data(), 1, text.size(), f ) == text.size();
	return ( std::fclose( f ) == 0 ) && ok;
}

static std::vector<uint8_t> ReadAll( const fs::path &path )
{
	std::vector<uint8_t> bytes;
	FILE *f = std::fopen( path.string().c_str(), "rb" );
	if ( !f ) return bytes;
	uint8_t buf[65536];
	size_t n;
	while ( ( n = std::fread( buf, 1, sizeof( buf ), f ) ) > 0 )
		bytes.insert( bytes.end(), buf, buf + n );
	std::fclose( f );
	return bytes;
}

// Bounds-checked little-endian reads. The on-disk structs are packed, so go
// through memcpy instead of casting.
template <class T>
static T Read( const std::vector<uint8_t> &b, size_t at )
{
	T v{};
	if ( at > b.size() || b.size() - at < sizeof( T ) )
	{
		CHECK( false, "read at +%zu is outside a %zu-byte file", at, b.size() );
		return v;
	}
	std::memcpy( &v, b.data() + at, sizeof( T ) );
	return v;
}

// --------------------------------------------------------------------------
// Running the compiler
// --------------------------------------------------------------------------

struct Workspace
{
	std::string studiomdl;
	fs::path    src;     // QC + SMD
	fs::path    game;    // holds gameinfo.txt; models land in game/models
	std::string launcher = "";   // goes in front of the command, e.g. "arch -arm64 "

	fs::path Output( const std::string &name, const char *ext ) const
	{
		return game / "models" / "e2e" / ( name + ext );
	}
};

struct CompileResult
{
	bool        ok;
	std::string log;
};

static CompileResult Compile( const Workspace &ws, const std::string &name, const std::string &qcBody )
{
	// A stale file from an earlier run must not be able to pass the test.
	for ( const char *ext : { ".mdl", ".vvd", ".phy", ".dx80.vtx", ".dx90.vtx" } )
	{
		std::error_code ec;
		fs::remove( ws.Output( name, ext ), ec );
	}

	const fs::path qc  = ws.src / ( name + ".qc" );
	const fs::path log = ws.src / ( name + ".log" );
	WriteText( qc, "$modelname \"e2e/" + name + ".mdl\"\n$cdmaterials \"e2e\"\n" + qcBody );

	std::string cmd = ws.launcher + "\"" + ws.studiomdl + "\" -nosw -noxbox -game \"" + ws.game.string() +
	                  "\" \"" + qc.string() + "\" > \"" + log.string() + "\" 2>&1";
#if defined( _WIN32 )
	cmd = "\"" + cmd + "\"";   // cmd.exe strips one outer pair of quotes
#endif
	std::fflush( nullptr );
	const int status = std::system( cmd.c_str() );

	const std::vector<uint8_t> bytes = ReadAll( log );
	return { status == 0, std::string( bytes.begin(), bytes.end() ) };
}

static bool CompileOk( const Workspace &ws, const std::string &name, const std::string &qcBody )
{
	const CompileResult r = Compile( ws, name, qcBody );
	CHECK( r.ok, "studiomdl failed on %s.qc", name.c_str() );
	if ( !r.ok )
		std::fprintf( stderr, "--- %s.log ---\n%s\n---\n", name.c_str(), r.log.c_str() );
	return r.ok;
}

// --------------------------------------------------------------------------
// SMD building blocks
// --------------------------------------------------------------------------

static std::string Format( const char *fmt, ... )
{
	char buf[512];
	va_list args;
	va_start( args, fmt );
	std::vsnprintf( buf, sizeof( buf ), fmt, args );
	va_end( args );
	return buf;
}

struct V3 { double x, y, z; };

static std::string SmdVertex( int bone, V3 p, V3 n, double u, double v )
{
	return Format( "%d %.6f %.6f %.6f %.6f %.6f %.6f %.9f %.9f\n", bone, p.x, p.y, p.z, n.x, n.y, n.z, u, v );
}

static const char *const kOneBone =
	"version 1\nnodes\n0 \"root\" -1\nend\nskeleton\ntime 0\n0 0 0 0 0 0 0\nend\n";

// Triangles for an axis-aligned box. Normals point out from the box center so
// all faces share vertices, which is how studiomdl tells separate convex
// pieces of a collision mesh apart.
static std::string SmdBox( int bone, V3 c, V3 half )
{
	V3 p[8], n[8];
	for ( int i = 0; i < 8; ++i )
	{
		const V3 d = { ( i & 1 ) ? half.x : -half.x, ( i & 2 ) ? half.y : -half.y, ( i & 4 ) ? half.z : -half.z };
		const double len = std::sqrt( d.x * d.x + d.y * d.y + d.z * d.z );
		p[i] = { c.x + d.x, c.y + d.y, c.z + d.z };
		n[i] = { d.x / len, d.y / len, d.z / len };
	}
	static const int tris[12][3] = {
		{ 0, 2, 3 }, { 0, 3, 1 }, { 4, 5, 7 }, { 4, 7, 6 },   // -z +z
		{ 0, 1, 5 }, { 0, 5, 4 }, { 2, 6, 7 }, { 2, 7, 3 },   // -y +y
		{ 0, 4, 6 }, { 0, 6, 2 }, { 1, 3, 7 }, { 1, 7, 5 },   // -x +x
	};
	std::string out;
	for ( const auto &t : tris )
	{
		out += "mat\n";
		for ( int i : t )
			out += SmdVertex( bone, p[i], n[i], 0.0, 0.0 );
	}
	return out;
}

// --------------------------------------------------------------------------
// large_mesh: one mesh with more vertices than a signed 16-bit index holds
// --------------------------------------------------------------------------

static void TestLargeMesh( const Workspace &ws )
{
	// Separate triangles keep the triangle count (and so the compile time)
	// low while still going past vertex 32,767. The texcoords identify the
	// source triangle (u) and corner (v), and survive the compile untouched.
	const int    kTris    = 11000;
	const int    kVerts   = kTris * 3;
	const double kUScale  = 16384.0;   // power of two: u is exact in a float
	static_assert( 11000 * 3 > 32767, "test must exceed the signed 16-bit range" );

	std::string smd = std::string( kOneBone ) + "triangles\n";
	for ( int t = 0; t < kTris; ++t )
	{
		const double x = ( t % 100 ) * 4.0, y = ( t / 100 ) * 4.0;
		const V3 up = { 0, 0, 1 };
		smd += "mat\n";
		smd += SmdVertex( 0, { x,       y,       0 }, up, t / kUScale, 0.00 );
		smd += SmdVertex( 0, { x + 2.0, y,       0 }, up, t / kUScale, 0.25 );
		smd += SmdVertex( 0, { x,       y + 2.0, 0 }, up, t / kUScale, 0.50 );
	}
	smd += "end\n";
	WriteText( ws.src / "large.smd", smd );

	if ( !CompileOk( ws, "large", "$body body \"large.smd\"\n$sequence idle \"large.smd\"\n" ) )
		return;

	// .vvd: 64-byte header, then 48-byte vertices with the texcoord at +40.
	const std::vector<uint8_t> vvd = ReadAll( ws.Output( "large", ".vvd" ) );
	const int    vvdVerts = Read<int32_t>( vvd, 16 );
	const size_t vvdData  = (size_t) Read<int32_t>( vvd, 56 );
	CHECK( vvdVerts == kVerts, ".vvd holds %d vertices, expected %d", vvdVerts, kVerts );
	if ( vvdVerts != kVerts || vvd.size() < vvdData + (size_t) kVerts * 48 )
		return;

	// .vtx: header -> body part -> model -> LOD -> mesh -> strip groups. Each
	// level stores (count, offset) with the offset relative to itself.
	const std::vector<uint8_t> vtx = ReadAll( ws.Output( "large", ".dx90.vtx" ) );
	const size_t bodyPart = (size_t) Read<int32_t>( vtx, 32 );
	const size_t model    = bodyPart + Read<int32_t>( vtx, bodyPart + 4 );
	const size_t lod      = model    + Read<int32_t>( vtx, model + 4 );
	const int    meshes   = Read<int32_t>( vtx, lod );
	const size_t mesh     = lod      + Read<int32_t>( vtx, lod + 4 );
	const int    groups   = Read<int32_t>( vtx, mesh );
	const size_t group0   = mesh     + Read<int32_t>( vtx, mesh + 4 );
	CHECK( meshes == 1, "expected one mesh, got %d", meshes );
	if ( g_failures )
		return;

	std::vector<int> vertexUses( kVerts, 0 );
	std::vector<int> triangleUses( kTris, 0 );
	int badTriangles = 0;
	for ( int g = 0; g < groups && !g_failures; ++g )
	{
		const size_t group      = group0 + (size_t) g * 25;
		const int    numVerts   = Read<int32_t>( vtx, group );
		const size_t verts      = group + Read<int32_t>( vtx, group + 4 );
		const size_t indices    = group + Read<int32_t>( vtx, group + 12 );
		const int    numStrips  = Read<int32_t>( vtx, group + 16 );
		const size_t strips     = group + Read<int32_t>( vtx, group + 20 );

		// Strip-group vertex -> mesh vertex: an unsigned 16-bit field at +4.
		std::vector<int> meshVert( numVerts > 0 ? numVerts : 0 );
		for ( int i = 0; i < numVerts && !g_failures; ++i )
		{
			meshVert[i] = Read<uint16_t>( vtx, verts + (size_t) i * 9 + 4 );
			CHECK( meshVert[i] < kVerts, "mesh vertex %d out of range", meshVert[i] );
			if ( meshVert[i] < kVerts )
				++vertexUses[ meshVert[i] ];
		}

		for ( int s = 0; s < numStrips && !g_failures; ++s )
		{
			const size_t strip      = strips + (size_t) s * 27;
			const int    numIndices = Read<int32_t>( vtx, strip );
			const int    firstIndex = Read<int32_t>( vtx, strip + 4 );
			CHECK( Read<uint8_t>( vtx, strip + 18 ) & 0x01, "strip %d is not a triangle list", s );
			for ( int i = 0; i + 2 < numIndices && !g_failures; i += 3 )
			{
				// All three corners must come from the same source triangle.
				int tri[3], corners = 0;
				for ( int c = 0; c < 3; ++c )
				{
					const int index = Read<uint16_t>( vtx, indices + (size_t)( firstIndex + i + c ) * 2 );
					CHECK( index < numVerts, "index %d out of range", index );
					if ( index >= numVerts )
						return;
					const size_t v = vvdData + (size_t) meshVert[index] * 48 + 40;
					tri[c] = (int) std::lround( Read<float>( vvd, v ) * kUScale );
					corners |= 1 << ( (int) std::lround( Read<float>( vvd, v + 4 ) * 4.0 ) & 7 );
				}
				const bool same = tri[0] == tri[1] && tri[1] == tri[2] && tri[0] >= 0 && tri[0] < kTris;
				int bits = 0;
				for ( int b = corners; b; b &= b - 1 ) ++bits;
				if ( !same || bits != 3 ) ++badTriangles;
				else                      ++triangleUses[ tri[0] ];
			}
		}
	}
	CHECK( badTriangles == 0, "%d triangles join corners of different source triangles", badTriangles );

	int missingVerts = 0, wrongTris = 0;
	for ( int n : vertexUses )   missingVerts += ( n == 0 );
	for ( int n : triangleUses ) wrongTris    += ( n != 1 );
	CHECK( missingVerts == 0, "%d of %d vertices are never referenced", missingVerts, kVerts );
	CHECK( wrongTris == 0, "%d of %d triangles are missing or duplicated", wrongTris, kTris );
}

// --------------------------------------------------------------------------
// limitrotation: $limitrotation <bone> <sequence...>
// --------------------------------------------------------------------------

static std::string SwingSmd( double endAngle )
{
	std::string smd = "version 1\nnodes\n0 \"root\" -1\n1 \"tail\" 0\nend\nskeleton\n";
	const int kFrames = 11;
	for ( int f = 0; f < kFrames; ++f )
		smd += Format( "time %d\n0 0 0 0 0 0 0\n1 0 0 20 %.6f 0 0\n", f, endAngle * f / ( kFrames - 1 ) );
	return smd + "end\n";
}

struct Alignment { bool found; uint32_t flags; float q[4]; };

static Alignment ReadAlignment( const fs::path &mdlPath, const char *boneName )
{
	const std::vector<uint8_t> mdl = ReadAll( mdlPath );
	const int    numBones = Read<int32_t>( mdl, 156 );
	const size_t bones    = (size_t) Read<int32_t>( mdl, 160 );
	CHECK( numBones > 0 && numBones <= 128, "%s: bad bone count %d", mdlPath.string().c_str(), numBones );
	for ( int i = 0; i < numBones && i < 128; ++i )
	{
		const size_t bone = bones + (size_t) i * 216;
		const size_t name = bone + Read<int32_t>( mdl, bone );
		const size_t len  = std::strlen( boneName ) + 1;
		if ( name + len > mdl.size() || std::memcmp( &mdl[name], boneName, len ) != 0 )
			continue;
		Alignment a = { true, Read<uint32_t>( mdl, bone + 160 ), {} };
		for ( int c = 0; c < 4; ++c )
			a.q[c] = Read<float>( mdl, bone + 144 + (size_t) c * 4 );
		return a;
	}
	return { false, 0, {} };
}

static void TestLimitRotation( const Workspace &ws )
{
	const double kPi = 3.14159265358979323846;
	const uint32_t kBoneFixedAlignment = 0x00100000;

	WriteText( ws.src / "tail.smd",
		"version 1\nnodes\n0 \"root\" -1\n1 \"tail\" 0\nend\nskeleton\ntime 0\n0 0 0 0 0 0 0\n1 0 0 20 0 0 0\nend\n"
		"triangles\n" + SmdBox( 0, { 0, 0, 9 }, { 4, 4, 9 } ) + SmdBox( 1, { 0, 0, 30 }, { 2, 2, 10 } ) + "end\n" );
	WriteText( ws.src / "swing_pos.smd", SwingSmd(  150.0 * kPi / 180.0 ) );
	WriteText( ws.src / "swing_neg.smd", SwingSmd( -150.0 * kPi / 180.0 ) );

	const std::string body =
		"$body body \"tail.smd\"\n$sequence idle \"tail.smd\"\n"
		"$sequence swing_pos \"swing_pos.smd\"\n$sequence swing_neg \"swing_neg.smd\"\n";

	// The two sequences swing in opposite directions, so the sign of the
	// stored alignment shows which one was used. Each covers 0..150 degrees:
	// midpoint 75, averaged with the rest pose gives 37.5.
	const double expected = std::sin( 0.5 * 37.5 * kPi / 180.0 );
	const struct { const char *model, *args; double x; } cases[] = {
		{ "limit_pos",  "\"swing_pos\"",               expected },
		{ "limit_neg",  "\"swing_neg\"",              -expected },
		{ "limit_both", "\"swing_pos\" \"swing_neg\"", 0.0      },
		{ "limit_all",  "",                            0.0      },
	};
	for ( const auto &c : cases )
	{
		if ( !CompileOk( ws, c.model, body + "$limitrotation \"tail\" " + c.args + "\n" ) )
			continue;
		const Alignment a = ReadAlignment( ws.Output( c.model, ".mdl" ), "tail" );
		CHECK( a.found, "%s: bone \"tail\" is missing", c.model );
		CHECK( a.flags & kBoneFixedAlignment, "%s: BONE_FIXED_ALIGNMENT not set (flags 0x%08x)", c.model, a.flags );
		CHECK( std::fabs( a.q[0] - c.x ) < 0.02 && std::fabs( a.q[1] ) < 0.001 && std::fabs( a.q[2] ) < 0.001,
		       "%s: alignment (%.4f %.4f %.4f %.4f), expected x near %.4f",
		       c.model, a.q[0], a.q[1], a.q[2], a.q[3], c.x );
	}

	// A misspelled sequence has to be reported, not ignored.
	const CompileResult r = Compile( ws, "limit_typo", body + "$limitrotation \"tail\" \"no_such_seq\"\n" );
	CHECK( !r.ok, "a $limitrotation naming an unknown sequence compiled" );
	CHECK( r.log.find( "unknown sequence \"no_such_seq\"" ) != std::string::npos,
	       "no error naming the unknown sequence; log:\n%s", r.log.c_str() );
}

// --------------------------------------------------------------------------
// inertia: mass center, rotation inertia and surface deviation in the .phy
// --------------------------------------------------------------------------

struct Box { V3 center, half; };

static void TestInertiaCase( const Workspace &ws, const std::string &name, const std::vector<Box> &boxes )
{
	std::string smd = std::string( kOneBone ) + "triangles\n";
	for ( const Box &b : boxes )
		smd += SmdBox( 0, b.center, b.half );
	WriteText( ws.src / ( name + ".smd" ), smd + "end\n" );
	if ( !CompileOk( ws, name, "$body body \"" + name + ".smd\"\n$surfaceprop \"default\"\n$sequence idle \"" + name + ".smd\"\n"
	                           "$collisionmodel \"" + name + ".smd\"\n{\n\t$mass 50\n\t$concave\n}\n" ) )
		return;

	// studiomdl turns every model a quarter turn about Z: (x, y) -> (-y, x).
	std::vector<Box> turned;
	for ( const Box &b : boxes )
		turned.push_back( { { -b.center.y, b.center.x, b.center.z }, { b.half.y, b.half.x, b.half.z } } );

	// Closed form. For a box, the mean of x^2 about its own center is hx^2/3;
	// moving to the shared center of mass adds the squared distance.
	double volume = 0;
	V3 com = { 0, 0, 0 }, m2 = { 0, 0, 0 };
	for ( const Box &b : turned )
	{
		const double v = 8 * b.half.x * b.half.y * b.half.z;
		volume += v;
		com.x += v * b.center.x;  com.y += v * b.center.y;  com.z += v * b.center.z;
	}
	com = { com.x / volume, com.y / volume, com.z / volume };
	auto sq = []( double d ) { return d * d; };
	for ( const Box &b : turned )
	{
		const double w = 8 * b.half.x * b.half.y * b.half.z / volume;
		m2.x += w * ( sq( b.half.x ) / 3 + sq( b.center.x - com.x ) );
		m2.y += w * ( sq( b.half.y ) / 3 + sq( b.center.y - com.y ) );
		m2.z += w * ( sq( b.half.z ) / 3 + sq( b.center.z - com.z ) );
	}
	// Valve's files hold sqrt(b^2 + c^2) per axis, in square meters, with
	// Source (x, y, z) stored as (x, -z, y).
	const double k = 0.0254 * 0.0254;
	const double expected[3] = { k * std::hypot( m2.y, m2.z ), k * std::hypot( m2.x, m2.y ), k * std::hypot( m2.x, m2.z ) };
	const double center[3]   = { 0.0254 * com.x, -0.0254 * com.z, 0.0254 * com.y };

	// 16-byte file header, int solidSize, 28-byte surface header, then the
	// compact surface: float massCenter[3], float rotationInertia[3].
	const std::vector<uint8_t> phy = ReadAll( ws.Output( name, ".phy" ) );
	const int solids = Read<int32_t>( phy, 8 );
	CHECK( solids == 1, "%s: expected 1 solid, got %d", name.c_str(), solids );
	const size_t surface = 16 + 4 + 28;
	for ( int a = 0; a < 3; ++a )
	{
		const double c = Read<float>( phy, surface + (size_t) a * 4 );
		const double i = Read<float>( phy, surface + 12 + (size_t) a * 4 );
		CHECK( std::fabs( c - center[a] ) < 1e-4, "%s: mass center[%d] = %.6f, expected %.6f", name.c_str(), a, c, center[a] );
		CHECK( std::fabs( i / expected[a] - 1 ) < 1e-3, "%s: inertia[%d] = %.6f, expected %.6f (%+.1f%%)",
		       name.c_str(), a, i, expected[a], ( i / expected[a] - 1 ) * 100 );
	}

	// Surface deviation: how far a surface point can sit sideways from the mass
	// center, measured along its own face, as a fraction (of 250) of the radius.
	// The engine uses it to tell how fast a surface moves when the solid spins.
	// On a box the extremes are the corners, each seen from its three faces.
	double radius = 0, lever = 0;
	for ( const Box &b : turned )
		for ( int corner = 0; corner < 8; ++corner )
		{
			const double x = b.center.x + ( ( corner & 1 ) ? b.half.x : -b.half.x ) - com.x;
			const double y = b.center.y + ( ( corner & 2 ) ? b.half.y : -b.half.y ) - com.y;
			const double z = b.center.z + ( ( corner & 4 ) ? b.half.z : -b.half.z ) - com.z;
			radius = std::max( radius, std::sqrt( x * x + y * y + z * z ) );
			lever  = std::max( { lever, std::hypot( x, y ), std::hypot( y, z ), std::hypot( x, z ) } );
		}
	const int deviation = Read<uint8_t>( phy, surface + 28 ), wanted = (int) std::ceil( 250 * lever / radius );
	CHECK( std::fabs( Read<float>( phy, surface + 24 ) / ( 0.0254 * radius ) - 1 ) < 1e-3, "%s: wrong radius", name.c_str() );
	CHECK( deviation == wanted, "%s: surface deviation is %d, expected %d", name.c_str(), deviation, wanted );
}

static void TestInertia( const Workspace &ws )
{
	// One hull, away from the origin: how the axes combine.
	TestInertiaCase( ws, "inertia_single", { { { 10, -6, 20 }, { 16, 8, 4 } } } );
	// Two different hulls, apart on every axis: distance from the shared center.
	TestInertiaCase( ws, "inertia_double", { { { -20, 5, 0 }, { 6, 4, 10 } }, { { 24, -8, 12 }, { 9, 5, 3 } } } );
}

// --------------------------------------------------------------------------
// Generated geometry, and reading it back out of a compiled model
// --------------------------------------------------------------------------

// Every vertex gets an id that is unique in the whole model and is stored in
// its u texcoord, which studiomdl copies through untouched. That identifies
// each compiled vertex no matter how the compiler reordered or split things.
static const double kIdScale = 1048576.0;   // power of two: id / kIdScale is exact in a float

struct Geometry
{
	struct Vert { V3 pos; double v; int bone; };
	struct Tri  { std::array<int, 3> id; int material; };   // ids ascending

	std::vector<Vert>        verts;
	std::vector<Tri>         tris;
	std::vector<std::string> materials;
};

static int MaterialIndex( Geometry &g, const std::string &name )
{
	const auto it = std::find( g.materials.begin(), g.materials.end(), name );
	if ( it != g.materials.end() )
		return (int)( it - g.materials.begin() );
	g.materials.push_back( name );
	return (int) g.materials.size() - 1;
}

// A flat grid of (cells + 1)^2 shared vertices. Returns its SMD triangles.
static std::string AddGrid( Geometry &g, const std::string &material, V3 origin, int cells, int bone = 0 )
{
	const int first = (int) g.verts.size(), side = cells + 1, mat = MaterialIndex( g, material );
	for ( int y = 0; y < side; ++y )
		for ( int x = 0; x < side; ++x )
			g.verts.push_back( { { origin.x + x, origin.y + y, origin.z }, y / 64.0, bone } );

	std::string smd;
	auto corner = [&]( int id )
	{
		const Geometry::Vert &p = g.verts[id];
		smd += Format( "%d %g %g %g 0 0 1 %.12g %g\n", p.bone, p.pos.x, p.pos.y, p.pos.z, id / kIdScale, p.v );
	};
	auto tri = [&]( int a, int b, int c )
	{
		smd += material + "\n";
		corner( a ); corner( b ); corner( c );
		std::array<int, 3> id = { a, b, c };
		std::sort( id.begin(), id.end() );
		g.tris.push_back( { id, mat } );
	};
	for ( int y = 0; y < cells; ++y )
		for ( int x = 0; x < cells; ++x )
		{
			const int a = first + y * side + x;
			tri( a, a + 1, a + side + 1 );
			tri( a, a + side + 1, a + side );
		}
	return smd;
}

struct Compiled
{
	struct Vert     { V3 pos; float tangent[4]; std::string bone; };
	struct Model    { int numVerts, numMeshes; };
	struct BodyPart { std::string name; int base; std::vector<Model> models; };

	bool                                  ok = false;
	std::vector<std::string>              textures;
	std::vector<std::vector<std::string>> skins;        // [family][skinref]
	std::vector<BodyPart>                 bodyParts;
	std::vector<Geometry::Tri>            tris;         // material = index into textures
	std::map<int, Vert>                   verts;        // by id
	size_t                                vvdSize = 0, vtxSize = 0;
};

static std::string ReadString( const std::vector<uint8_t> &b, size_t at )
{
	std::string s;
	while ( at < b.size() && b[at] )
		s += (char) b[at++];
	return s;
}

static Compiled ReadCompiled( const Workspace &ws, const std::string &name )
{
	Compiled out;
	const int failuresBefore = g_failures;
	const std::vector<uint8_t> mdl = ReadAll( ws.Output( name, ".mdl" ) );
	const std::vector<uint8_t> vvd = ReadAll( ws.Output( name, ".vvd" ) );
	const std::vector<uint8_t> vtx = ReadAll( ws.Output( name, ".dx90.vtx" ) );
	out.vvdSize = vvd.size();
	out.vtxSize = vtx.size();
	auto I = [&]( const std::vector<uint8_t> &b, size_t at ) { return Read<int32_t>( b, at ); };

	const int numBones = I( mdl, 156 ), numTextures = I( mdl, 204 );
	const int numSkinRef = I( mdl, 220 ), numFamilies = I( mdl, 224 ), numBodyParts = I( mdl, 232 );
	const int numVerts = I( vvd, 16 );
	const size_t vertData = (size_t) I( vvd, 56 ), tangentData = (size_t) I( vvd, 60 );
	CHECK( numTextures >= 0 && numTextures < 4096 && numFamilies >= 0 && numFamilies < 4096 && numBodyParts >= 0 && numBodyParts < 4096,
	       "%s: unreadable .mdl header", name.c_str() );
	CHECK( I( vvd, 48 ) == 0, "%s: a single-LOD model should need no .vvd fixups", name.c_str() );
	CHECK( I( vtx, 28 ) == numBodyParts, "%s: .vtx has %d body parts, .mdl has %d", name.c_str(), I( vtx, 28 ), numBodyParts );
	if ( g_failures != failuresBefore )
		return out;

	std::vector<std::string> bones;
	for ( int i = 0; i < numBones; ++i )
	{
		const size_t bone = (size_t) I( mdl, 160 ) + (size_t) i * 216;
		bones.push_back( ReadString( mdl, bone + I( mdl, bone ) ) );
	}
	for ( int i = 0; i < numTextures; ++i )
	{
		const size_t tex = (size_t) I( mdl, 208 ) + (size_t) i * 64;
		out.textures.push_back( ReadString( mdl, tex + I( mdl, tex ) ) );
	}
	for ( int f = 0; f < numFamilies; ++f )
	{
		out.skins.emplace_back();
		for ( int r = 0; r < numSkinRef; ++r )
		{
			const int t = Read<int16_t>( mdl, (size_t) I( mdl, 228 ) + ( (size_t) f * numSkinRef + r ) * 2 );
			CHECK( t >= 0 && t < numTextures, "%s: skin %d ref %d names texture %d", name.c_str(), f, r, t );
			out.skins.back().push_back( t >= 0 && t < numTextures ? out.textures[t] : "" );
		}
	}

	for ( int bp = 0; bp < numBodyParts && g_failures == failuresBefore; ++bp )
	{
		const size_t part  = (size_t) I( mdl, 236 ) + (size_t) bp * 16;
		const size_t vpart = (size_t) I( vtx, 32 ) + (size_t) bp * 8;
		out.bodyParts.push_back( { ReadString( mdl, part + I( mdl, part ) ), I( mdl, part + 8 ), {} } );
		const int numModels = I( mdl, part + 4 );
		CHECK( I( vtx, vpart ) == numModels, "%s: body part %d: .vtx model count differs", name.c_str(), bp );
		for ( int m = 0; m < numModels && g_failures == failuresBefore; ++m )
		{
			const size_t model  = part + I( mdl, part + 12 ) + (size_t) m * 148;
			const size_t vmodel = vpart + I( vtx, vpart + 4 ) + (size_t) m * 8;
			const size_t vlod   = vmodel + I( vtx, vmodel + 4 );
			const int numMeshes = I( mdl, model + 72 );
			out.bodyParts.back().models.push_back( { I( mdl, model + 80 ), numMeshes } );
			CHECK( I( vtx, vlod ) == numMeshes, "%s: model %d: .vtx mesh count differs", name.c_str(), m );
			for ( int k = 0; k < numMeshes && g_failures == failuresBefore; ++k )
			{
				const size_t mesh  = model + I( mdl, model + 76 ) + (size_t) k * 116;
				const size_t vmesh = vlod + I( vtx, vlod + 4 ) + (size_t) k * 9;
				const int material  = I( mdl, mesh );
				const int meshVerts = I( mdl, mesh + 8 );
				const int firstVert = I( mdl, model + 84 ) / 48 + I( mdl, mesh + 12 );
				CHECK( material >= 0 && material < numTextures, "%s: mesh material %d of %d", name.c_str(), material, numTextures );

				for ( int g = 0; g < I( vtx, vmesh ) && g_failures == failuresBefore; ++g )
				{
					const size_t group   = vmesh + I( vtx, vmesh + 4 ) + (size_t) g * 25;
					const int    count   = I( vtx, group );
					const size_t verts   = group + I( vtx, group + 4 );
					const size_t indices = group + I( vtx, group + 12 );
					std::vector<int> ids;
					for ( int i = 0; i < count && g_failures == failuresBefore; ++i )
					{
						const int local = Read<uint16_t>( vtx, verts + (size_t) i * 9 + 4 );
						const int index = firstVert + local;
						CHECK( local < meshVerts && index < numVerts, "%s: vertex %d is outside its mesh", name.c_str(), local );
						const size_t v = vertData + (size_t) index * 48, t = tangentData + (size_t) index * 16;
						const int id = (int) std::lround( Read<float>( vvd, v + 40 ) * kIdScale );
						const int b  = Read<uint8_t>( vvd, v + 12 );
						Compiled::Vert vert = { { Read<float>( vvd, v + 16 ), Read<float>( vvd, v + 20 ), Read<float>( vvd, v + 24 ) },
						                        {}, b < numBones ? bones[b] : "?" };
						for ( int c = 0; c < 4; ++c )
							vert.tangent[c] = Read<float>( vvd, t + (size_t) c * 4 );
						out.verts[id] = vert;
						ids.push_back( id );
					}
					for ( int s = 0; s < I( vtx, group + 16 ) && g_failures == failuresBefore; ++s )
					{
						const size_t strip = group + I( vtx, group + 20 ) + (size_t) s * 27;
						const int numIndices = I( vtx, strip ), first = I( vtx, strip + 4 );
						CHECK( Read<uint8_t>( vtx, strip + 18 ) & 0x01, "%s: strip is not a triangle list", name.c_str() );
						for ( int i = 0; i + 2 < numIndices && g_failures == failuresBefore; i += 3 )
						{
							std::array<int, 3> id = {};
							for ( int c = 0; c < 3; ++c )
							{
								const int index = Read<uint16_t>( vtx, indices + (size_t)( first + i + c ) * 2 );
								CHECK( index < count, "%s: index %d of %d", name.c_str(), index, count );
								id[c] = index < count ? ids[index] : -1;
							}
							std::sort( id.begin(), id.end() );
							out.tris.push_back( { id, material } );
						}
					}
				}
			}
		}
	}
	out.ok = g_failures == failuresBefore;
	return out;
}

// Every source triangle is there exactly once, on the right material, with its
// vertices in the right place on the right bone.
static void CheckGeometry( const std::string &name, const Geometry &g, const Compiled &c, const std::vector<std::string> &bones )
{
	typedef std::pair<std::array<int, 3>, std::string> Key;
	std::vector<Key> want, got;
	for ( const auto &t : g.tris ) want.push_back( { t.id, g.materials[t.material] } );
	for ( const auto &t : c.tris ) got.push_back( { t.id, c.textures[t.material] } );
	std::sort( want.begin(), want.end() );
	std::sort( got.begin(), got.end() );
	std::vector<Key> missing, extra;
	std::set_difference( want.begin(), want.end(), got.begin(), got.end(), std::back_inserter( missing ) );
	std::set_difference( got.begin(), got.end(), want.begin(), want.end(), std::back_inserter( extra ) );
	CHECK( missing.empty() && extra.empty(), "%s: %zu of %zu triangles missing, %zu unexpected", name.c_str(), missing.size(), want.size(), extra.size() );

	int wrong = 0;
	for ( size_t id = 0; id < g.verts.size(); ++id )
	{
		const auto it = c.verts.find( (int) id );
		if ( it == c.verts.end() ) { ++wrong; continue; }
		const V3 p = g.verts[id].pos, q = it->second.pos;
		if ( std::fabs( q.x - p.x ) > 0.001 || std::fabs( q.y - p.y ) > 0.001 || std::fabs( q.z - p.z ) > 0.001 ||
		     it->second.bone != bones[ g.verts[id].bone ] )
			++wrong;
	}
	CHECK( wrong == 0 && c.verts.size() == g.verts.size(), "%s: %d of %zu vertices missing, moved or on the wrong bone", name.c_str(), wrong, g.verts.size() );
}

static void CheckFails( const Workspace &ws, const std::string &name, const std::string &qcBody, const std::string &message )
{
	const CompileResult r = Compile( ws, name, qcBody );
	CHECK( !r.ok, "%s compiled, expected an error", name.c_str() );
	CHECK( r.log.find( message ) != std::string::npos, "%s: no \"%s\" in the log:\n%s", name.c_str(), message.c_str(), r.log.c_str() );
}

// --------------------------------------------------------------------------
// maxverts: $maxverts <limit> [clamp]
// --------------------------------------------------------------------------

static void TestMaxVerts( const Workspace &ws )
{
	const std::string skeleton =
		"version 1\nnodes\n0 \"root\" -1\n1 \"tip\" 0\nend\nskeleton\ntime 0\n0 0 0 0 0 0 0\n1 0 0 10 0 0 0\nend\n";
	const std::vector<std::string> bones = { "root", "tip" };

	// "big" has 3 x 1,681 = 5,043 vertices, the other two 441 each.
	Geometry all;
	WriteText( ws.src / "big.smd", skeleton + "triangles\n" + AddGrid( all, "red", { 0, 0, 0 }, 40, 0 ) +
	           AddGrid( all, "green", { 50, 0, 0 }, 40, 1 ) + AddGrid( all, "blue", { 0, 50, 0 }, 40, 0 ) + "end\n" );
	WriteText( ws.src / "hat.smd",  skeleton + "triangles\n" + AddGrid( all, "red",  { 0, 0, 20 }, 20, 1 ) + "end\n" );
	WriteText( ws.src / "belt.smd", skeleton + "triangles\n" + AddGrid( all, "blue", { 0, 0, 40 }, 20, 0 ) + "end\n" );
	const std::string body =
		"$bodygroup hat\n{\n\tstudio \"hat.smd\"\n\tblank\n}\n$body big \"big.smd\"\n$bodygroup belt\n{\n\tblank\n\tstudio \"belt.smd\"\n}\n";
	const std::string idle = "$sequence idle \"big.smd\"\n";

	if ( !CompileOk( ws, "mv_none", body + idle ) )
		return;
	const Compiled whole = ReadCompiled( ws, "mv_none" );
	CHECK( whole.bodyParts.size() == 3, "expected 3 body parts without $maxverts, got %zu", whole.bodyParts.size() );
	CheckGeometry( "mv_none", all, whole, bones );

	const struct { const char *name, *before, *after; int limit; bool split; } cases[] = {
		{ "mv_65536",  "$maxverts 65536\n",     "",                       65536, false },   // what most QCs have
		{ "mv_exact",  "",                      "$maxverts 5043\n",        5043, false },   // at the limit is not over it
		{ "mv_limit",  "$maxverts 2000\n",      "",                        2000, true  },
		{ "mv_clamp",  "",                      "$maxverts 4000 1500\n",   1500, true  },   // also: may follow $body
		{ "mv_range",  "$maxverts 10\n",        "",                        1024, true  },   // held to 1,024..65,536
		{ "mv_huge",   "$maxverts 9999999\n",   "",                       65536, false },
	};
	for ( const auto &c : cases )
	{
		if ( !CompileOk( ws, c.name, c.before + body + c.after + idle ) )
			continue;
		const Compiled out = ReadCompiled( ws, c.name );
		if ( !out.ok || out.bodyParts.size() < 3 )
		{
			CHECK( false, "%s: unreadable output", c.name );
			continue;
		}
		CheckGeometry( c.name, all, out, bones );
		CHECK( ( out.bodyParts.size() > 3 ) == c.split, "%s: %zu body parts", c.name, out.bodyParts.size() );

		// Body group numbers are used by maps and scripts, so the groups in
		// the QC have to keep their place and their base.
		for ( int i = 0; i < 3; ++i )
			CHECK( out.bodyParts[i].name == whole.bodyParts[i].name && out.bodyParts[i].base == whole.bodyParts[i].base &&
			       out.bodyParts[i].models.size() == whole.bodyParts[i].models.size(), "%s: body part %d changed", c.name, i );
		int parts = 0;
		for ( size_t i = 0; i < out.bodyParts.size(); ++i )
		{
			CHECK( i < 3 || out.bodyParts[i].models.size() == 1, "%s: an added body part is switchable", c.name );
			for ( const auto &m : out.bodyParts[i].models )
				CHECK( m.numVerts <= c.limit, "%s: a model has %d vertices, limit %d", c.name, m.numVerts, c.limit );
			parts += (int) out.bodyParts[i].models.size();
		}
		CHECK( !c.split || parts <= 4 + 2 * ( 5043 / c.limit + 1 ), "%s: split into needlessly many models (%d)", c.name, parts );

		// Shading has to stay continuous across the cuts.
		int seams = 0;
		for ( const auto &v : out.verts )
			for ( int a = 0; a < 4; ++a )
				seams += std::fabs( v.second.tangent[a] - whole.verts.at( v.first ).tangent[a] ) > 1e-5;
		CHECK( seams == 0, "%s: %d tangent components changed", c.name, seams );
	}

	// These can't be split without changing what the model does.
	CheckFails( ws, "mv_group", "$maxverts 2000\n$bodygroup outfit\n{\n\tstudio \"big.smd\"\n\tstudio \"hat.smd\"\n}\n" + idle,
	            "is over the $maxverts limit of 2000" );
	CheckFails( ws, "mv_lod", "$maxverts 2000\n$body big \"big.smd\"\n" + idle + "$lod 10\n{\n\treplacemodel \"big.smd\" \"hat.smd\"\n}\n",
	            "is over the $maxverts limit of 2000" );
}

// --------------------------------------------------------------------------
// materials: up to 128 per model, and skins that swap many of them
// --------------------------------------------------------------------------

static void TestMaterials( const Workspace &ws )
{
	const int kMax = 128, kSwapped = 40;
	const std::vector<std::string> bones = { "root" };
	auto patches = []( Geometry &g, int count )
	{
		std::string smd = std::string( kOneBone ) + "triangles\n";
		for ( int i = 0; i < count; ++i )
			smd += AddGrid( g, Format( "mat_%03d", i ), { ( i % 16 ) * 4.0, ( i / 16 ) * 4.0, 0 }, 2 );
		return smd + "end\n";
	};

	// Every material on its own mesh of one model.
	Geometry full;
	WriteText( ws.src / "full.smd", patches( full, kMax ) );
	if ( CompileOk( ws, "mat_full", "$body body \"full.smd\"\n$sequence idle \"full.smd\"\n" ) )
	{
		const Compiled out = ReadCompiled( ws, "mat_full" );
		CHECK( (int) out.textures.size() == kMax, "%zu materials, expected %d", out.textures.size(), kMax );
		CheckGeometry( "mat_full", full, out, bones );
	}

	// 88 materials on the mesh, and a second skin that replaces 40 of them.
	Geometry skinned;
	WriteText( ws.src / "skinned.smd", patches( skinned, kMax - kSwapped ) );
	std::string group = "$texturegroup skins\n{\n\t{";
	for ( int i = 0; i < kSwapped; ++i ) group += Format( " \"mat_%03d\"", i );
	group += " }\n\t{";
	for ( int i = 0; i < kSwapped; ++i ) group += Format( " \"alt_%03d\"", i );
	group += " }\n}\n";
	if ( CompileOk( ws, "mat_skins", "$body body \"skinned.smd\"\n" + group + "$sequence idle \"skinned.smd\"\n" ) )
	{
		const Compiled out = ReadCompiled( ws, "mat_skins" );
		CHECK( (int) out.textures.size() == kMax, "%zu materials, expected %d", out.textures.size(), kMax );
		CheckGeometry( "mat_skins", skinned, out, bones );
		CHECK( out.skins.size() == 2, "%zu skins, expected 2", out.skins.size() );
		int wrong = 0;
		for ( size_t r = 0; out.skins.size() == 2 && r < out.textures.size(); ++r )
		{
			const std::string &base = out.textures[r];
			const bool swapped = base.compare( 0, 4, "mat_" ) == 0 && std::atoi( base.c_str() + 4 ) < kSwapped;
			wrong += out.skins[0][r] != base;
			wrong += out.skins[1][r] != ( swapped ? "alt_" + base.substr( 4 ) : base );
		}
		CHECK( wrong == 0, "%d wrong entries in the skin table", wrong );
	}

	Geometry over;
	WriteText( ws.src / "over.smd", patches( over, kMax + 1 ) );
	CheckFails( ws, "mat_over", "$body body \"over.smd\"\n$sequence idle \"over.smd\"\n", "Too many materials used, max 128" );

	std::string deep = "$texturegroup skins\n{\n";
	for ( int i = 0; i < 33; ++i ) deep += Format( "\t{ \"mat_%03d\" }\n", i );
	CheckFails( ws, "mat_deep", "$body body \"skinned.smd\"\n" + deep + "}\n$sequence idle \"skinned.smd\"\n", "Too many skins in $texturegroup" );
}

// --------------------------------------------------------------------------
// weightlist: one $weightlist naming every bone of a large skeleton
// --------------------------------------------------------------------------

static void TestWeightList( const Workspace &ws )
{
	const int kBones = 120;
	std::string nodes = "version 1\nnodes\n", pose = "skeleton\ntime 0\n", tris = "triangles\n", list;
	for ( int i = 0; i < kBones; ++i )
	{
		nodes += Format( "%d \"bone_%03d\" %d\n", i, i, i ? 0 : -1 );
		pose  += Format( "%d %d 0 0 0 0 0\n", i, i * 4 );
		tris  += SmdBox( i, { i * 4.0, 0, 0 }, { 1, 1, 1 } );
		list  += Format( "\t\"bone_%03d\" %g\n", i, ( i % 9 ) / 8.0 );
	}
	WriteText( ws.src / "many.smd", nodes + "end\n" + pose + "end\n" + tris + "end\n" );

	const struct { const char *model, *command, *use; } cases[] = {
		{ "wl_named",   "$weightlist \"all\"", " weightlist \"all\"" },
		{ "wl_default", "$defaultweightlist",  ""                    },
	};
	for ( const auto &c : cases )
	{
		if ( !CompileOk( ws, c.model, std::string( "$body body \"many.smd\"\n" ) + c.command + " {\n" + list + "}\n$sequence idle \"many.smd\"" + c.use + "\n" ) )
			continue;
		const std::vector<uint8_t> mdl = ReadAll( ws.Output( c.model, ".mdl" ) );
		const int    numBones = Read<int32_t>( mdl, 156 );
		const size_t seq      = (size_t) Read<int32_t>( mdl, 192 );
		const size_t weights  = seq + Read<int32_t>( mdl, seq + 156 );
		CHECK( numBones == kBones, "%s: %d bones, expected %d", c.model, numBones, kBones );
		int wrong = 0;
		for ( int i = 0; i < numBones && numBones == kBones; ++i )
		{
			const size_t bone = (size_t) Read<int32_t>( mdl, 160 ) + (size_t) i * 216;
			const std::string name = ReadString( mdl, bone + Read<int32_t>( mdl, bone ) );
			const double want = ( std::atoi( name.c_str() + 5 ) % 9 ) / 8.0;
			wrong += std::fabs( Read<float>( mdl, weights + (size_t) i * 4 ) - want ) > 1e-6;
		}
		CHECK( wrong == 0, "%s: %d of %d bones have the wrong weight", c.model, wrong, numBones );
	}

	std::string tooMany;
	for ( int i = 0; i < 129; ++i )
		tooMany += Format( "\t\"extra_%03d\" 1\n", i );
	CheckFails( ws, "wl_over", "$body body \"many.smd\"\n$weightlist \"all\" {\n" + tooMany + "}\n$sequence idle \"many.smd\"\n",
	            "Too many bones in weightlist 'all', max 128" );
}

// --------------------------------------------------------------------------
// total_verts: more vertices in the whole model than the old fixed buffers held
// --------------------------------------------------------------------------

static void TestTotalVerts( const Workspace &ws )
{
	// 5 bodies x 28 materials x 1,600 vertices = 224,000. Each limit on its own
	// (vertices per body, materials) stays well inside its range.
	const int kBodies = 5, kMaterials = 28, kCells = 39;
	Geometry all;
	std::string qc;
	for ( int b = 0; b < kBodies; ++b )
	{
		std::string smd = std::string( kOneBone ) + "triangles\n";
		for ( int m = 0; m < kMaterials; ++m )
			smd += AddGrid( all, Format( "mat_%02d", m ), { ( m % 7 ) * 50.0, ( m / 7 ) * 50.0, b * 10.0 }, kCells );
		const std::string file = Format( "body%d.smd", b );
		WriteText( ws.src / file, smd + "end\n" );
		qc += Format( "$body body%d \"%s\"\n", b, file.c_str() );
	}
	if ( !CompileOk( ws, "total", qc + "$sequence idle \"body0.smd\"\n" ) )
		return;
	const Compiled out = ReadCompiled( ws, "total" );
	CheckGeometry( "total", all, out, { "root" } );
	// The sizes that used to be fixed; without this the test could go stale.
	CHECK( out.vvdSize > 8u << 20, ".vvd is only %zu bytes", out.vvdSize );
	CHECK( out.vtxSize > 4u << 20, ".dx90.vtx is only %zu bytes", out.vtxSize );
}

// --------------------------------------------------------------------------
// same_bytes: a universal Mac build holds an arm64 and an x86_64 compiler, and
// both have to turn the same model into the same bytes
// --------------------------------------------------------------------------

static void TestSameBytes( const Workspace &ws )
{
	const char *const kArchs[2] = { "arm64", "x86_64" };
	for ( const char *arch : kArchs )
	{
		if ( std::system( Format( "arch -%s /usr/bin/true 2>/dev/null", arch ).c_str() ) == 0 )
			continue;
		std::printf( "this Mac cannot run %s programs\n", arch );
		g_skipped = true;
		return;
	}

	// A chain of bones at uneven angles, waving over 20 frames: thousands of
	// trig calls, matrix products and normalizations feed the stored poses,
	// bounding boxes and compressed animation, so a last-digit difference in
	// any of them shows up.
	const int kBones = 100;
	std::string nodes = "version 1\nnodes\n";
	for ( int b = 0; b < kBones; ++b )
		nodes += Format( "%d \"bone%d\" %d\n", b, b, b % 10 == 0 ? ( b ? 0 : -1 ) : b - 1 );
	nodes += "end\nskeleton\n";
	const auto pose = [&]( int frame )
	{
		std::string s = Format( "time %d\n", frame );
		for ( int b = 0; b < kBones; ++b )
			s += Format( "%d %.6f %.6f %.6f %.6f %.6f %.6f\n", b, 1.7 + b % 3, 0.31 * ( b % 7 ), 2.9,
			             std::sin( b * 1.37 + frame * 0.21 ), std::sin( b * 2.11 + frame * 0.17 ), std::sin( b * 0.73 - frame * 0.29 ) );
		return s;
	};
	std::string ref = nodes + pose( 0 ) + "end\ntriangles\n", wave = nodes;
	for ( int b = 0; b < kBones; ++b )
		ref += SmdBox( b, { 3.1 * ( b % 10 ), 2.3 * ( b / 10 ), 1.9 * ( b % 4 ) }, { 0.7, 0.9 + 0.01 * b, 1.1 } );
	for ( int f = 0; f < 20; ++f )
		wave += pose( f );
	WriteText( ws.src / "ref.smd", ref + "end\n" );
	WriteText( ws.src / "wave.smd", wave + "end\n" );

	std::string qc =
		"$body body \"ref.smd\"\n$sequence idle \"ref.smd\"\n$sequence wave \"wave.smd\" fps 30\n"
		"$animation base \"ref.smd\"\n$sequence layer \"wave.smd\" subtract base 0 delta\n"
		"$limitrotation \"bone5\" \"wave\"\n";
	// Attachments store their rotation matrix as plain floats. These angles sit
	// where Apple's float cosine rounds differently on the two CPUs.
	for ( int i = 0; i < 6; ++i )
		qc += Format( "$attachment \"a%d\" \"bone%d\" 1 2 3 rotate %.6f 0 0\n", i, i, 0.013978 + i * 0.000002 );
	std::vector<const char *> outputs = { ".mdl", ".vvd", ".dx80.vtx", ".dx90.vtx" };
#if defined( E2E_HAVE_VPHYSICS )
	qc += "$collisionjoints \"ref.smd\"\n{\n\t$mass 50\n}\n";
	outputs.push_back( ".phy" );
#endif

	std::vector<std::vector<uint8_t>> files[2];
	for ( int i = 0; i < 2; ++i )
	{
		Workspace half = ws;
		half.launcher = Format( "arch -%s ", kArchs[i] );
		if ( !CompileOk( half, "same", qc ) )
			return;
		for ( const char *ext : outputs )
			files[i].push_back( ReadAll( ws.Output( "same", ext ) ) );
	}
	for ( size_t f = 0; f < outputs.size(); ++f )
	{
		const std::vector<uint8_t> &a = files[0][f], &b = files[1][f];
		size_t differing = 0;
		for ( size_t i = 0; i < std::min( a.size(), b.size() ); ++i )
			differing += a[i] != b[i];
		CHECK( !a.empty(), "no %s was written", outputs[f] );
		CHECK( a == b, "%s: %zu bytes from arm64, %zu from x86_64, %zu of them differ", outputs[f], a.size(), b.size(), differing );
	}
}

int main( int argc, char **argv )
{
	static const struct { const char *name; void ( *run )( const Workspace & ); } kTests[] = {
		{ "large_mesh",    TestLargeMesh     },
		{ "limitrotation", TestLimitRotation },
		{ "inertia",       TestInertia       },
		{ "maxverts",      TestMaxVerts      },
		{ "materials",     TestMaterials     },
		{ "weightlist",    TestWeightList    },
		{ "total_verts",   TestTotalVerts    },
		{ "same_bytes",    TestSameBytes     },
	};
	if ( argc != 4 )
	{
		std::fprintf( stderr, "usage: %s <studiomdl> <work-dir> <test>\ntests:", argv[0] );
		for ( const auto &t : kTests )
			std::fprintf( stderr, " %s", t.name );
		std::fprintf( stderr, "\n" );
		return 2;
	}
	const std::string test = argv[3];
	// Native separators: CMake passes forward slashes, cmd.exe wants its own.
	const fs::path exe  = fs::absolute( argv[1] ).make_preferred();
	const fs::path root = ( fs::absolute( argv[2] ) / test ).make_preferred();
	const Workspace ws = { exe.string(), root / "src", root / "game" };

	std::error_code ec;
	fs::create_directories( ws.src, ec );
	fs::create_directories( ws.game, ec );
	WriteText( ws.game / "gameinfo.txt",
		"\"GameInfo\"\n{\n\tgame \"e2e\"\n\tFileSystem\n\t{\n\t\tSteamAppId 243750\n"
		"\t\tSearchPaths\n\t\t{\n\t\t\tGame |gameinfo_path|.\n\t\t}\n\t}\n}\n" );

	bool found = false;
	for ( const auto &t : kTests )
	{
		if ( test != t.name )
			continue;
		found = true;
		t.run( ws );
	}
	if ( !found ) { std::fprintf( stderr, "unknown test \"%s\"\n", test.c_str() ); return 2; }

	if ( g_skipped && g_failures == 0 )
	{
		std::printf( "%s: SKIPPED\n", test.c_str() );
		return 77;   // SKIP_RETURN_CODE in CMakeLists.txt
	}
	std::printf( "%s: %s (%d failures)\n", test.c_str(), g_failures ? "FAIL" : "PASS", g_failures );
	return g_failures ? 1 : 0;
}
