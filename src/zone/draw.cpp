/*
 * The native zone renderer's drawing (draw.hpp). One root signature:
 *   0  CBV b0      the frame's constants (the upload ring's slot)
 *   1  4 constants b1: the object, the piece's first index, its flags
 *   2  SRV t0      the zone's vertices (48 bytes)        3  SRV t1  its indices (32-bit) (the second map's for its objects)
 *   4  SRV t2      the frame's objects (80 bytes)        5  SRV t3  its lamps (32 bytes)
 *   6  table t4    the piece's texture                   7  table t5  its normal map, or (kPackRelief) the texture pack's
 *                                                                     height (BC4) from the pack region's height block
 *   8  CBV b2      the sun's shadows and the lamps (src/render/sun_shadows.hpp's block: the ring's slot)
 *   9  SRV t6      World FX's shadow map copy with the lamps' cubes (sun_shadows.hpp), or the ring when there's none
 *                  (never read then)
 *   s0             anisotropic x8, wrapping, mip bias -0.5 (the zone pass draws without mips: MIPFILTER NONE; the
 *                  game's textures have one level, an overlay's bigger copies step down to the game's size:
 *                  zm::texture::levels, as do the texture pack's); the colour map sampled with draw_options'
 *                  texture_bias more (the pack's under FSR) when it isn't 0
 * Pipelines are made as targets of new formats or sample counts come, one for each (blended, cull, door) set, and with
 * the light split as a second target when it's given (light_split.hpp; blended pieces leave it as it is).
 */

#include <windows.h>
#include <d3dcompiler.h>
#include "draw.hpp"
#include "hemi_spec.hpp"
#include "light_split.hpp"
#include "zone_gpu.hpp"
#include "../host/retire.hpp"
#include "../host/native_shaders.hpp"
#include "../render/sun_shadows.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>

namespace hifi::zone
{
	namespace
	{
		namespace zm = bake::zonemesh;

		// (set_parallax: the parallax's depth for every renderer's next pass; 0 none)
		std::atomic<float> g_parallax { 0.0f };

		const char *kShader = R"(
// A lighting environment (frame.hpp's frame_env): the zone's own is 0
struct env_t
{
	float4 sun_dir;      // toward the sun, world
	float4 sun;          // fixed-function pieces' sun colour
	float4 sun_bump;     // bump pieces' (c6)
	float4 ambient;      // fixed-function pieces' ambient
	float4 ambient_bump; // bump pieces' (c7)
	float4 fog;          // rgb; w: scale / (end - start)
	float4 fog_end;      // x: end
};
cbuffer frame_constants : register(b0)
{
	row_major float4x4 view_proj;
	float4 options;      // x: per-pixel lighting; yzw: the camera (the fixed-function pieces' range fog)
	env_t envs[8];
	float4 tex_bias;     // x: the colour map's extra mip bias (the texture pack's under FSR); 0: Sample as ever;
	                     // y: (kPackRelief) the parallax's depth ([textures] parallax: set_parallax); 0: none
};
cbuffer draw_constants : register(b1)
{
	uint object_index;
	uint first_index;
	uint piece;          // kBump, kTested, kDoorEnv, kMapped (a normal map: used per pixel), kBlended, kPackRelief
	uint relief;         // kPackRelief: the height's relief scale (float bits: gpu_zone::height_written); else 0
};
struct vertex { float3 pos; float3 normal; uint colour; float2 uv; float3 sway; };
// (env: its own | a door's << 8; lamp: x the game's 4 lamps, a byte each, 255 none; yzw unused, all ones)
struct object { float4 c0; float4 c1; float4 c2; uint flags; uint model; float sway; uint env; uint4 lamp; };
struct lamp_t { float3 pos; float range; float3 colour; float att2; };
StructuredBuffer<vertex> vertices : register(t0);
StructuredBuffer<uint> indices : register(t1);
StructuredBuffer<object> objects : register(t2);
StructuredBuffer<lamp_t> lamps : register(t3);
Texture2D colour_map : register(t4);
Texture2D normal_map : register(t5); // (kPackRelief: the texture pack's height, BC4: its red)
SamplerState wrap : register(s0);

static const uint kBump = 1, kTested = 2, kDoorEnv = 4, kMapped = 8, kBlended = 16, kPackRelief = 32, kMaxLamps = 64; // (frame.hpp's kMaxLamps)
// (a piece flag more: a door's blended piece, which writes the depth but not the light split. Lit from the block as
// every piece is: World FX adds nothing of its own any more)
static const uint kOverDepth = 64;
// HiFi XI's own look per pixel (hemi_spec.hpp). The ambient from a sky: x kSkyAbove on what faces up, x kSkyBelow on
// what faces down, tinted kSkyTint toward the fog's hue from above and the sun's (its light off the ground) from below;
// a town's street seen from it comes out as bright as the game's on the whole (the ground's a little brighter, walls a
// little darker). The sun's highlight on pieces with a normal map: kSpec at a full one, sharper on brighter texels.
static const float kSkyAbove = 1.1, kSkyBelow = 0.7, kSkyTint = 0.2;
static const float kSpec = 0.05, kSpecBroad = 12, kSpecSharp = 40;

// The piece's environment: its object's, or for a door's bit-28 piece the door's (never past the 8 there are)
env_t env_of(object o)
{
	return envs[((piece & kDoorEnv) != 0 ? o.env >> 8 : o.env) & 7];
}

float3 to_world(object o, float3 p) { return float3(dot(float4(p, 1), o.c0), dot(float4(p, 1), o.c1), dot(float4(p, 1), o.c2)); }
// A direction through the inverse transpose of the object's matrix, not normalized: how Direct3D 8 carries a normal
// into its lighting (NORMALIZENORMALS off in the zone pass, 17C21A), and what the bump shader's object-space light
// (c4, the sun through the object's inverse matrix) comes to; an object scaled by s is lit 1 / s as brightly
float3 dir_light(object o, float3 d)
{
	const float3 r0 = float3(o.c0.x, o.c1.x, o.c2.x), r1 = float3(o.c0.y, o.c1.y, o.c2.y), r2 = float3(o.c0.z, o.c1.z, o.c2.z);
	const float3 a = cross(r1, r2), b = cross(r2, r0), c = cross(r0, r1);
	const float det = dot(r0, a);
	return (d.x * a + d.y * b + d.z * c) / (abs(det) > 1e-12 ? det : 1e-12);
}
float4 unpack(uint c) { return float4((c >> 16) & 255, (c >> 8) & 255, c & 255, c >> 24) / 255.0; }

// The object's lamps (point lights: attenuation 1 / (a2 d^2) within their range). The game's light stops dead at its
// range, still at an eighth of its colour (a2 0.5, range 3-6): a hard circle round each lamp that the eye takes for a
// dark ring past it (in game, 2026-10-26; the game's own drawing has it too, softened by its vertices). Here it fades
// to none over the outer 40% of the range instead.
float3 one_lamp(uint i, float3 world, float3 n)
{
	// (an index past the frame's lamps, 255 for none, is never read: the compiler may load before the test, and a root
	// SRV has no bounds: on the GPU such a read went to a wild address and hung it. Lamp 0 is read instead.)
	const bool used = i < kMaxLamps;
	const lamp_t l = lamps[used ? i : 0];
	const float3 d = l.pos - world;
	const float d2 = dot(d, d);
	const float r2 = l.range * l.range;
	if (!used || d2 > r2)
		return 0;
	const float edge = 1.0 - smoothstep(0.36, 1.0, d2 / max(r2, 1e-6));
	return edge * l.colour * max(0, dot(n, d * rsqrt(max(d2, 1e-6)))) / max(l.att2 * d2, 1e-3);
}
// The game's own: the 4 its object names (per vertex, as the game lights it)
float3 lamp_light(object o, float3 world, float3 n)
{
	float3 sum = 0;
	[unroll] for (uint k = 0; k < 4; ++k)
		sum += one_lamp((o.lamp.x >> (8 * k)) & 255, world, n);
	return sum;
}
// (Every lamp of the frame in reach of the object lit this way, 89af2a3's near_lamp_light, lit a Mog House far too
// bright and was taken out again, 7688ae9. What lights a wall beside a lamp its object doesn't name is World FX's tuned
// glow, added here per pixel when the block has the lamps: sun_shadows.hpp's sl_glow, in shade below.)

// (per pixel, kPackRelief: M9, docs/texture-pack/zones.md "Pack normals") The tilt from the texture pack's height at uv,
// as the game's own normal maps have it (zonemesh::sobel): red the slope along v, green along u, both in the game's
// units (relief: 4 x span x the map's texels a game texel), so a height made from the game's bump map gives back its
// normals. The differences one level-0 texel each way through the mip-mapped, filtered height: at a distance the
// smaller levels' smoother slope, so the relief doesn't sparkle. Only the light it gives changes, never the colour.
// (the UV's own derivatives given, dx and dy: the same as Sample's at the pixel's uv, and right at a parallax's uv too)
float3 pack_tilt(float2 uv, float2 dx, float2 dy)
{
	float w, h;
	normal_map.GetDimensions(w, h);
	const float2 e = 1.0 / max(float2(w, h), 1.0);
	const float l = normal_map.SampleGrad(wrap, uv - float2(e.x, 0), dx, dy).r, r = normal_map.SampleGrad(wrap, uv + float2(e.x, 0), dx, dy).r;
	const float u = normal_map.SampleGrad(wrap, uv - float2(0, e.y), dx, dy).r, d = normal_map.SampleGrad(wrap, uv + float2(0, e.y), dx, dy).r;
	const float k = asfloat(relief);
	return normalize(float3(k * (u - d), k * (l - r), 1));
}

// (per pixel, kPackRelief with tex_bias.y: parallax occlusion, docs/texture-pack/zones.md "Parallax") The uv the eye
// meets on the height under the flat surface: the view ray from where it enters the relief's top (half its depth above
// the triangle, so a texel at mid height stays where it was) stepped down through the height (BC4 red, 1 the top) to
// where it goes under, then between the last two steps. The depth: tex_bias.y x kParallaxTexels of the height map's
// texels as uv (the record's span is far too small for it). The surface's frame from the uv's and the world's derivatives (dx, dy
// the uv's): gu, gv the uv's gradients in the world. Faded out where a pixel covers 8 or more of the map's texels
// (it moves little there) and toward edge-on (the offset held at 4 times the depth). sun: how much of the
// sun reaches the point met, the relief's own shadow from a short walk toward the sun (the slope's light is pack_tilt's).
static const float kParallaxTexels = 1.2; // (Bastok Markets' cobbles in zone_view: 1.2 stands them up, 2.4 lumpy, 0.6 faint)
float2 parallax_uv(float2 uv0, float3 world, float3 n, float3 sun_dir, float2 dx, float2 dy, out float sun)
{
	sun = 1;
	float w, h;
	normal_map.GetDimensions(w, h);
	const float texels = max(length(dx * float2(w, h)), length(dy * float2(w, h)));
	const float fade = 1 - smoothstep(3.0, 8.0, texels);
	const float3 dp1 = ddx(world), dp2 = ddy(world);
	const float3 p1 = cross(dp2, n), p2 = cross(n, dp1);
	const float det = dot(dp1, p1);
	const float3 v = normalize(options.yzw - world);
	const float nv = dot(n, v);
	if (fade <= 0 || abs(det) < 1e-20 || nv <= 0.02)
		return uv0;
	const float3 gu = (p1 * dx.x + p2 * dy.x) / det, gv = (p1 * dx.y + p2 * dy.y) / det;
	// (the world's length of a uv unit; the depth in uv)
	const float per_uv = rsqrt(max(length(gu) * length(gv), 1e-20));
	const float depth = fade * tex_bias.y * kParallaxTexels / max(w, 1.0) * per_uv;
	const float2 full = -depth / max(nv, 0.25) * float2(dot(v, gu), dot(v, gv));
	const float steps = lerp(24.0, 8.0, saturate(nv));
	const float2 step_uv = full / steps;
	const float step_d = 1.0 / steps;
	float2 uv = uv0 - 0.5 * full, prev = uv;
	float d = 0, gap = 1 - normal_map.SampleGrad(wrap, uv, dx, dy).r, prev_gap = gap;
	[loop] for (uint k = 0; k < 24; ++k)
	{
		if (float(k) >= steps || gap <= 0)
			break;
		prev = uv;
		prev_gap = gap;
		uv += step_uv;
		d += step_d;
		gap = (1 - normal_map.SampleGrad(wrap, uv, dx, dy).r) - d;
	}
	const float t = gap < 0 ? gap / (gap - prev_gap) : 0;
	const float2 at = lerp(uv, prev, saturate(t));
	// The relief's own shadow: 8 steps from the point met toward the sun, through what's above it
	const float nl = dot(n, sun_dir);
	if (nl > 0.02)
	{
		const float s0 = normal_map.SampleGrad(wrap, at, dx, dy).r;
		const float2 up_uv = depth / max(nl, 0.25) * float2(dot(sun_dir, gu), dot(sun_dir, gv)) * (1 - s0);
		float block = 0;
		[unroll] for (uint k = 1; k <= 8; ++k)
		{
			const float f = k / 8.0;
			const float above = normal_map.SampleGrad(wrap, at + up_uv * f, dx, dy).r - (s0 + (1 - s0) * f);
			block = max(block, above * (1 - f) * 6);
		}
		sun = 1 - 0.8 * saturate(block) * fade;
	}
	return at;
}
)"
// (two literals: MSVC's limit on one)
R"(
// (per pixel) The env's ambient a from its sky, at the facing n (world, its length the object's scale)
float3 sky_ambient(env_t e, float3 a, float3 n)
{
	return hemi_ambient(a, n, kSkyBelow, kSkyAbove, kSkyTint, e.fog.rgb, e.sun.rgb);
}
// (per pixel) The sun's highlight on a piece with a normal map (none on others, nor on alpha-tested ones: leaves and
// grilles only glitter with it): at the facing n, sun the sun's colour, t the texel. Glossier where the texel is
// brighter (a worn flagstone, not the dirt in its joints) and where the vertex colour doesn't darken it (the game's
// baked shade under eaves and in corners).
float3 piece_spec(env_t e, float3 world, float3 n, float3 sun, float4 vcol, float4 t)
{
	if ((piece & (kMapped | kTested)) != kMapped)
		return 0;
	const float3 k = float3(0.2126, 0.7152, 0.0722);
	const float gloss = smoothstep(0.1, 0.6, dot(t.rgb, k)) * saturate(2 * dot(vcol.rgb, k));
	return sun_spec(n, e.sun_dir.xyz, options.yzw - world, sun, lerp(kSpecBroad, kSpecSharp, gloss), kSpec * gloss);
}

struct v2p
{
	float4 pos : SV_Position;
	float4 lit : COLOR0;       // fixed-function: the lit colour (saturated), vertex alpha
	float4 vcol : COLOR1;      // the vertex colour
	float3 light_ts : TEXCOORD0; // bump: the sun in the game's tangent frame (T.L, B.L, N.L)
	float3 lamps : TEXCOORD1;    // bump: vertex colour x the lamps
	float2 uv : TEXCOORD2;
	float fog : TEXCOORD3;
	float3 world : TEXCOORD4;
	float3 normal : TEXCOORD5;
	float depth : TEXCOORD6;     // the view depth (the light split's)
	float share : TEXCOORD7;     // fixed-function: the sun's share of lit (light_share)
};

v2p vs(uint vid : SV_VertexID)
{
	const object o = objects[object_index];
	const uint tri = vid / 3, corner = vid - tri * 3;
	const uint i0 = indices[first_index + tri * 3], i1 = indices[first_index + tri * 3 + 1], i2 = indices[first_index + tri * 3 + 2];
	const vertex v = vertices[corner == 0 ? i0 : corner == 1 ? i1 : i2];
	const float3 world = to_world(o, v.pos + v.sway * o.sway);
	const float3 n = dir_light(o, v.normal);
	const env_t e = env_of(o);
	v2p r;
	r.pos = mul(float4(world, 1), view_proj);
	// (the fixed-function pieces' fog by the distance from the camera, RANGEFOGENABLE as dgVoodoo reports FOGRANGE; the
	// bump shader's by the view depth, its oFog from w)
	const float fog_at = (piece & kBump) != 0 ? r.pos.w : distance(world, options.yzw);
	r.fog = saturate((e.fog_end.x - fog_at) * e.fog.w);
	r.uv = v.uv;
	r.world = world;
	r.normal = n;
	r.depth = r.pos.w;
	r.vcol = unpack(v.colour);
	const float3 lamp_rgb = lamp_light(o, world, n);
	r.lamps = r.vcol.rgb * lamp_rgb;
	r.light_ts = 0;
	r.share = 0;
	if ((piece & kBump) != 0)
	{
		// 170B30: per triangle, D = (p2 - p1)(u0 - u1) - (p0 - p1)(u2 - u1), the direction u is constant along, the
		// same for each corner; T = D x N; the shader's B = N x T
		const vertex a = vertices[i0], b = vertices[i1], c = vertices[i2];
		const float3 D = (c.pos - b.pos) * (a.uv.x - b.uv.x) - (a.pos - b.pos) * (c.uv.x - b.uv.x);
		const float l2 = dot(D, D);
		const float3 Dn = l2 > 0 ? D * rsqrt(l2) : 0;
		const float3 T = cross(Dn, v.normal), B = cross(v.normal, T);
		// (oD1 is a colour: each of them clamped to -1..1 as it is)
		r.light_ts = clamp(float3(dot(dir_light(o, T), e.sun_dir.xyz), dot(dir_light(o, B), e.sun_dir.xyz), dot(n, e.sun_dir.xyz)), -1.0, 1.0);
		r.lit = r.vcol;
	}
	else
	{
		const float3 rest = r.vcol.rgb * e.ambient.rgb + r.lamps;
		r.lit = float4(saturate(r.vcol.rgb * e.sun.rgb * max(0, dot(n, e.sun_dir.xyz)) + rest), r.vcol.a);
		r.share = light_share(r.lit.rgb, saturate(rest));
	}
	return r;
}

// The piece's colour; share: the sun's share of its light (light_share); shadowed: what the published block holds was
// applied to it (per pixel, sun_shadows.hpp: the sun's and clouds' shadows on the sun's term alone, before the texture,
// the game's lamps and ambient as they are; World FX's lamp glow added after the texture): the light split's mark
float4 shade(v2p i, out float share, out bool shadowed)
{
	shadowed = false;
	float3 glow = 0;
	const env_t e = env_of(objects[object_index]);
	const float2 dx = ddx(i.uv), dy = ddy(i.uv);
	// (parallax: per pixel on a solid piece with the pack's relief, while tex_bias.y says so; the same for a whole draw.
	// Its uv for the colour and the relief alike, sampled with the pixel's own derivatives: no seams where it jumps)
	const bool deep = options.x > 0 && tex_bias.y > 0 && (piece & (kPackRelief | kTested | kBlended)) == kPackRelief;
	float2 uv = i.uv;
	float sun_seen = 1;
	[branch] if (deep)
		uv = parallax_uv(i.uv, i.world, normalize(i.normal), e.sun_dir.xyz, dx, dy, sun_seen);
	// (a branch on a constant, the same for every pixel: with no bias, the instruction as it always was)
	float4 t;
	[branch] if (deep)
		t = colour_map.SampleGrad(wrap, uv, dx * exp2(tex_bias.x), dy * exp2(tex_bias.x));
	else if (tex_bias.x != 0)
		t = colour_map.SampleBias(wrap, i.uv, tex_bias.x);
	else
		t = colour_map.Sample(wrap, i.uv);
	const float a = saturate(4 * t.a * i.vcol.a);
	if ((piece & kTested) != 0 && a <= 96.0 / 255.0)
		discard;
	float3 lit, spec = 0;
	const bool bump = (piece & kBump) != 0;
#ifdef GBUF
	float3 gbuf_n = normalize(i.normal);
#endif
	if (options.x > 0)
	{
		// Per pixel: the sun and the lamps at each pixel; a normal map in the frame its UVs give (its green is the
		// slope along u, its red along v)
		// (the normal's length kept: the object's scale in its light, as per vertex)
		const float scale = length(i.normal);
		float3 n = i.normal / max(scale, 1e-6);
		// (every piece with a normal map uses it here, not only the bump shader's models: this is HiFi XI's own look; the
		// texture pack's height in its place where it has one, and on pieces with none: kPackRelief)
		if ((piece & (kMapped | kPackRelief)) != 0)
		{
			float3 m;
			[branch] if ((piece & kPackRelief) != 0)
				m = pack_tilt(uv, dx, dy);
			else
				m = normal_map.Sample(wrap, i.uv).rgb * 2 - 1;
			const float3 dp1 = ddx(i.world), dp2 = ddy(i.world);
			const float2 du1 = ddx(i.uv), du2 = ddy(i.uv);
			const float3 p1 = cross(dp2, n), p2 = cross(n, dp1);
			float3 U = p1 * du1.x + p2 * du2.x, V = p1 * du1.y + p2 * du2.y;
			const float s = rsqrt(max(max(dot(U, U), dot(V, V)), 1e-20));
			n = normalize(m.g * U * s + m.r * V * s + m.b * n);
		}
#ifdef GBUF
		gbuf_n = n;
#endif
		n *= scale;
		const float3 s_rgb = bump ? e.sun_bump.rgb : e.sun.rgb, a_rgb = bump ? e.ambient_bump.rgb : e.ambient.rgb;
		// (the lamps the game names for the object, as per vertex: the game's own look)
		const float3 rest = i.vcol.rgb * sky_ambient(e, a_rgb, n) + i.vcol.rgb * lamp_light(objects[object_index], i.world, n);
		// (the sun's shadows looked up here, from the mesh's own facing: sun_shadows.hpp; 1 when there are none to apply)
		const float in_sun = ss_sun_seen(i.world, i.normal / max(scale, 1e-6), 0.0);
		lit = saturate(i.vcol.rgb * s_rgb * sun_seen * in_sun * saturate(dot(n, e.sun_dir.xyz)) + rest);
		share = light_share(lit, saturate(rest));
		// (the highlight goes on after the texture, the sun's all of it)
		spec = piece_spec(e, i.world, n, s_rgb, i.vcol, t) * in_sun;
		share = spec_share(share, 2 * lit * t.rgb, spec);
		// World FX's lamp glow (sun_shadows.hpp's lamps): onto the colour as drawn before the fog, by the facing it was lit
		// with (turned toward the camera, as World FX turns the light split's), its lamps' shadows from the mesh's own;
		// none of it the sun's
		[branch] if (sl_on())
		{
			const float3 toward = options.yzw - i.world;
			const float3 nl = n / max(scale, 1e-6), ng = i.normal / max(scale, 1e-6);
			const float3 c = 2 * lit * t.rgb + spec;
			// (the tuned look: by the texture and the baked vertex shade, faded by the light the pixel has already: lit)
			glow = sl_lit(sl_glow(i.world, dot(nl, toward) < 0 ? -nl : nl, dot(ng, toward) < 0 ? -ng : ng, false), c, 2 * t.rgb * i.vcol.rgb, lit);
			share = sl_share(share, c, glow);
		}
		shadowed = ss_on() || sl_on();
	}
	else if (bump)
	{
		const float3 m = normal_map.Sample(wrap, i.uv).rgb * 2 - 1;
		// (ps.1.1: texcoord t2 and t3, the sun and the ambient plus lamps each times the vertex colour, clamp to 0..1)
		const float3 t2 = saturate(i.vcol.rgb * e.sun_bump.rgb), t3 = saturate(i.vcol.rgb * e.ambient_bump.rgb + i.lamps);
		lit = saturate(t2 * saturate(dot(m, i.light_ts)) + t3);
		share = light_share(lit, t3);
	}
	else
	{
		lit = i.lit.rgb;
		share = i.share;
	}
	// Lit per vertex (the game's own look: [zone] perpixel off): the block looked up per pixel all the same. The shadow
	// takes the sun's share of the corner's light (light_share's: by brightness, where per pixel the sun's term itself is
	// taken); the lamps' glow goes on by the mesh's own facing
	[branch] if (options.x <= 0 && (ss_on() || sl_on()))
	{
		const float3 ng = normalize(i.normal);
		const float in_sun = ss_sun_seen(i.world, ng, 0.0);
		const float left = 1 - share * (1 - in_sun);
		lit *= left;
		share = share * in_sun / max(left, 1e-4);
		[branch] if (sl_on())
		{
			const float3 nl = dot(ng, options.yzw - i.world) < 0 ? -ng : ng;
			const float3 c = 2 * lit * t.rgb;
			glow = sl_lit(sl_glow(i.world, nl, nl, false), c, 2 * t.rgb * i.vcol.rgb, lit);
			share = sl_share(share, c, glow);
		}
		shadowed = true;
	}
	// (the world's alpha 1 of 255 marks a name facelift drew, left unshaded by World FX (grass.hlsl name_at): a solid
	// piece writes at least 2 instead, so the band where a ground layer's vertex alpha fades out doesn't come out 1 (Valkurm's
	// sand outlined in lines, 2026-10-27); a blended one keeps its own (it's also its colour's share), and blended over 2 or
	// more its result stays over 1.99)
#ifdef GBUF
	// (zone_view's buffers for offline mock-ups, never in the plugin: 1 the texture, 2 the normal, 3 the view depth and
	// 4 the piece's first index, each 24 bits, 5 the vertex colour; blended pieces left out)
	if ((piece & kBlended) != 0)
		return 0;
	const float g24 = GBUF == 3 ? floor(saturate(i.depth / 4000) * 16777215) : GBUF == 4 ? float(first_index) : 0;
	const float3 packed = float3(floor(g24 / 65536), floor(fmod(g24, 65536) / 256), fmod(g24, 256)) / 255;
	return float4(GBUF == 1 ? t.rgb : GBUF == 2 ? gbuf_n * 0.5 + 0.5 : GBUF == 5 ? i.vcol.rgb : packed, 1);
#endif
	return float4(lerp(e.fog.rgb, 2 * lit * t.rgb + spec + glow, i.fog), (piece & kBlended) != 0 ? a : max(a, 2.0 / 255.0));
}
float4 ps(v2p i) : SV_Target
{
	float share;
	bool shadowed;
	return shade(i, share, shadowed);
}
// (with the light split as well: light_split.hpp; the mesh's own facing, turned toward the camera)
struct light_out
{
	float4 colour : SV_Target0;
	uint light : SV_Target1;
};
light_out ps_light(v2p i)
{
	light_out o;
	float share;
	bool shadowed;
	o.colour = shade(i, share, shadowed);
	const float3 n = i.normal;
	// (the facing turned toward the camera; on a pixel lit with the texture pack's relief turned away instead: the light
	// split's mark, light_split.hpp "Marks", so World FX's own relief fades there. World FX turns it back either way)
	const float3 toward = dot(n, options.yzw - i.world) < 0 ? -n : n;
	o.light = light_word_ss(i.depth, (piece & kPackRelief) != 0 ? -toward : toward, share, shadowed);
	return o;
}
)";

		constexpr uint32_t kBump = 1, kTested = 2, kDoorEnv = 4, kMapped = 8, kBlended = 16, kPackRelief = 32, kOverDepth = 64;
		constexpr UINT64 kConstantsBytes = 1024;
		// Blended pieces' depth bias: the game sends ZBIAS 8 for them (notes-zone, "Blended pieces"), which dgVoodoo 2.87
		// makes DepthBias trunc(-2.5 ZBIAS) and SlopeScaledDepthBias -0.5 ZBIAS, no clamp (measured: dgvprobe ZBIAS_TEST)
		constexpr INT kBlendedDepthBias = -20;
		constexpr float kBlendedSlopeBias = -4.0f;
		struct gpu_object
		{
			float c[12];
			uint32_t flags, model;
			float sway;
			uint32_t env; // (its own | a door's << 8)
			uint32_t lamps[4]; // (the game's 4 a byte each; the rest unused, all ones: the shader's object)
		};
		static_assert(sizeof(gpu_object) == 80);
		static_assert(kMaxLamps == 64); // (the shader's kMaxLamps; and under 255: a lamp's byte)
		struct gpu_env
		{
			float sun_dir[4], sun[4], sun_bump[4], ambient[4], ambient_bump[4], fog[4], fog_end[4];
		};
		struct gpu_constants
		{
			float view_proj[16];
			float options[4];
			gpu_env envs[kMaxEnvs];
			float tex_bias[4]; // (x: draw_options::texture_bias)
		};
		static_assert(kMaxEnvs == 8); // (the shader's envs[8])
		static_assert(sizeof(gpu_constants) <= kConstantsBytes);
		// (a slot: the frame's constants, its objects, its lamps, then the sun's shadows' block at the next 256 bytes)
		constexpr UINT64 kObjectsAt = kConstantsBytes, kLampsAt = kConstantsBytes + UINT64(kMaxObjects) * sizeof(gpu_object);
		constexpr UINT64 kShadowAt = (kLampsAt + UINT64(kMaxLamps) * sizeof(frame_lamp) + 255) & ~UINT64(255);
		constexpr UINT64 kSlotBytes = kShadowAt + sun::kBlockBytes;

		template <typename T>
		void drop(T *&p)
		{
			if (p != nullptr)
				p->Release();
			p = nullptr;
		}

		void put3(float *to, const float *from, float w = 0.0f)
		{
			to[0] = from[0];
			to[1] = from[1];
			to[2] = from[2];
			to[3] = w;
		}

		// The renderers with breadcrumbs, for the GPU crash report's section
		std::mutex g_renderers_mutex;
		std::vector<const zone_renderer *> g_renderers;

		std::string crash_section()
		{
			std::unique_lock<std::mutex> lock(g_renderers_mutex, std::defer_lock);
			for (int i = 0; i < 50 && !lock.try_lock(); ++i)
				Sleep(10);
			if (!lock.owns_lock())
				return "The native zone pass's breadcrumbs: not read (busy)\n";
			std::string out;
			for (const zone_renderer *r : g_renderers)
				out += r->breadcrumbs();
			return out;
		}

		void forget_renderer(const zone_renderer *r)
		{
			std::lock_guard<std::mutex> lock(g_renderers_mutex);
			g_renderers.erase(std::remove(g_renderers.begin(), g_renderers.end(), r), g_renderers.end());
		}

		std::string note_text(const char *what, uint32_t draw, const zone_renderer::piece_note &n)
		{
			char line[400];
			char name[17] = {};
			std::memcpy(name, n.name, 16);
			for (int i = 15; i >= 0 && (name[i] == ' ' || name[i] == 0); --i)
				name[i] = 0;
			std::snprintf(line, sizeof(line), "  %s: draw %u: object %u (model %u \"%s\", at %.1f %.1f %.1f, flags 0x%X, %s), its piece %u (index %u, %u triangles, "
				"texture %d (%s), normal map %d%s, shader flags 0x%X); its game lamps (bytes, 255 none): %u %u %u %u\n",
				what, draw, n.object, n.model, name, n.at[0], n.at[1], n.at[2], n.object_flags, n.zone == 0 ? "the zone's" : "the second map's", n.piece,
				n.first_index, n.triangles, int(n.texture), n.pack ? "the texture pack's" : "the game's", int(n.normal_map),
				n.relief ? " (the texture pack's relief in its place)" : "", n.flags, n.lamps & 255, (n.lamps >> 8) & 255,
				(n.lamps >> 16) & 255, n.lamps >> 24);
			return line;
		}
	}

	void set_parallax(float depth)
	{
		g_parallax.store(std::isfinite(depth) && depth > 0.0f ? depth : 0.0f, std::memory_order_relaxed);
	}

	std::string breadcrumb_report()
	{
		return crash_section();
	}

	zone_renderer::~zone_renderer()
	{
		release();
	}

	void zone_renderer::make_breadcrumbs(ID3D12Device *device)
	{
		// (a device that can't write them, an older Direct3D 12 or WARP's: no breadcrumbs, everything else as before)
		D3D12_FEATURE_DATA_D3D12_OPTIONS3 o3 = {};
		if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS3, &o3, sizeof(o3))) ||
			(o3.WriteBufferImmediateSupportFlags & D3D12_COMMAND_LIST_SUPPORT_FLAG_DIRECT) == 0)
			return;
		D3D12_HEAP_PROPERTIES hp = {};
		hp.Type = D3D12_HEAP_TYPE_CUSTOM;
		hp.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_BACK;
		hp.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
		D3D12_RESOURCE_DESC bd = {};
		bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		bd.Width = 256;
		bd.Height = 1;
		bd.DepthOrArraySize = 1;
		bd.MipLevels = 1;
		bd.SampleDesc.Count = 1;
		bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		void *mapped = nullptr;
		if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&_crumbs))) ||
			FAILED(_crumbs->Map(0, nullptr, &mapped)))
		{
			drop(_crumbs);
			return;
		}
		std::memset(mapped, 0xFF, 12); // (nothing begun or finished yet, no setup step)
		_crumb_words = static_cast<const volatile uint32_t *>(mapped);
		_crumbs->SetName(L"hifixi: the zone pass's breadcrumbs");
		{
			std::lock_guard<std::mutex> lock(g_renderers_mutex);
			g_renderers.push_back(this);
		}
	}

	std::string zone_renderer::breadcrumbs() const
	{
		if (_crumb_words == nullptr)
			return std::string();
		// (the starts and the setup's steps are written as the GPU's command processor passes them, ahead of the
		// drawing; the finishes as each draw ends: a draw that hangs leaves later starts written, its finish not)
		const uint32_t begun = _crumb_words[0], done = _crumb_words[1], setup = _crumb_words[2];
		constexpr uint32_t kNone = 0xFFFFFFFFu;
		std::string out;
		char line[400];
		if (begun == kNone && setup == kNone)
		{
			std::snprintf(line, sizeof(line), "The native zone pass's breadcrumbs (renderer %p): no zone pass begun yet\n", static_cast<const void *>(this));
			return line;
		}
		auto at = [](uint32_t w) {
			char s[64];
			if (w == kNone)
				return std::string("none");
			std::snprintf(s, sizeof(s), "frame %u's draw %u", w >> 16, w & 0xFFFFu);
			return std::string(s);
		};
		std::snprintf(line, sizeof(line), "The native zone pass's breadcrumbs (renderer %p): the command processor (ahead of the drawing) had reached %s; the drawing "
			"had finished %s\n", static_cast<const void *>(this), at(begun).c_str(), at(done).c_str());
		out += line;
		if (setup != kNone)
		{
			const uint32_t s = setup & 0xFFFFu;
			const char *step = s == kStepBegun ? "begun (after the light split's clear), its targets not bound yet" :
				s == kStepTargets ? "its targets, viewport, root signature and constants bound; the zone's descriptor heap not yet" :
				s == kStepHeap ? "the zone's descriptor heap and buffers bound; the first pipeline not yet" :
				s == kStepPipeline ? "the first pipeline bound; then its constants, textures and the first draw's start" : "?";
			std::snprintf(line, sizeof(line), "  the setup of frame %u's pass got as far as: %s\n", setup >> 16, step);
			out += line;
		}

		std::lock_guard<std::mutex> lock(_notes_mutex);
		auto note_of = [this](uint32_t w) -> const frame_note * {
			if (w != kNone)
				for (const frame_note &n : _notes)
					if (n.tag == (w >> 16))
						return &n;
			return nullptr;
		};
		const frame_note *const fn = note_of(done), *const fb = note_of(begun), *const fs = note_of(setup);
		const uint32_t d = done & 0xFFFFu;
		const bool done_all = fn != nullptr && d + 1 >= fn->pieces.size();
		const bool newer_setup = setup != kNone && (done == kNone || (setup >> 16) != (done >> 16));
		const bool newer_begun = begun != kNone && (done == kNone || (begun >> 16) != (done >> 16));
		// Where the stop was: the first piece not finished, and the frame whose lamps to list
		const frame_note *stop = fn;
		const piece_note *next = nullptr;
		uint32_t next_draw = 0;
		if ((done_all || done == kNone) && newer_setup && (!newer_begun || (begun >> 16) != (setup >> 16)))
		{
			std::snprintf(line, sizeof(line), "  frame %u's zone pass hadn't started its first draw: the GPU stopped in its setup (the step above)\n", setup >> 16);
			out += line;
			stop = fs;
		}
		else if ((done_all || done == kNone) && newer_begun)
		{
			std::snprintf(line, sizeof(line), "  no draw of frame %u finished: the GPU stopped on its first draw\n", begun >> 16);
			out += line;
			stop = fb;
		}
		else if (done_all)
			out += "  every zone draw the GPU began it finished, and no later zone pass had begun: the stop came outside the zone pass\n";
		else
		{
			out += "  a zone draw not finished: the GPU stopped in the zone pass\n";
			if (fn != nullptr && d + 1 < fn->pieces.size())
			{
				next = &fn->pieces[d + 1];
				next_draw = d + 1;
			}
		}
		if (stop != fn && stop != nullptr && !stop->pieces.empty())
			next = &stop->pieces[0];
		if (fn != nullptr && d < fn->pieces.size())
			out += note_text("the last finished", d, fn->pieces[d]);
		if (next != nullptr)
			out += note_text("the next, not finished", next_draw, *next);
		if (stop != nullptr)
		{
			std::snprintf(line, sizeof(line), "  frame %u: %zu pieces drawn, per pixel %s, %zu lamps%s\n", stop->tag, stop->pieces.size(), stop->per_pixel ? "on" : "off",
				stop->lamps.size(), stop->lamps.empty() ? "" : ":");
			out += line;
			for (size_t i = 0; i < stop->lamps.size(); ++i)
			{
				const frame_lamp &l = stop->lamps[i];
				std::snprintf(line, sizeof(line), "    lamp %zu: at %g %g %g, range %g, colour %g %g %g, attenuation 2 %g\n", i, l.pos[0], l.pos[1], l.pos[2], l.range,
					l.colour[0], l.colour[1], l.colour[2], l.attenuation2);
				out += line;
			}
		}
		else
			out += "  (its frame's notes are gone: older than the last few)\n";
		return out;
	}

	void zone_renderer::release()
	{
		for (auto &p : _pipelines)
			if (p.second != nullptr)
				p.second->Release();
		_pipelines.clear();
		if (_ring != nullptr && _mapped != nullptr)
			_ring->Unmap(0, nullptr);
		_mapped = nullptr;
		drop(_ring);
		drop(_root);
		forget_renderer(this);
		if (_crumbs != nullptr && _crumb_words != nullptr)
			_crumbs->Unmap(0, nullptr);
		_crumb_words = nullptr;
		drop(_crumbs);
		if (_vs != nullptr)
			static_cast<ID3DBlob *>(_vs)->Release();
		if (_ps != nullptr)
			static_cast<ID3DBlob *>(_ps)->Release();
		if (_ps_light != nullptr)
			static_cast<ID3DBlob *>(_ps_light)->Release();
		_vs = _ps = _ps_light = nullptr;
		_device = nullptr;
	}

	std::vector<shaderwarm::job> zone_shader_jobs()
	{
		std::string source = std::string(light::kHlsl) + light::kHemiSpecHlsl + sun::hlsl("t6") + kShader;
#ifdef ZONE_GBUF
		if (const char *mode = std::getenv("ZONE_GBUF"); mode != nullptr && *mode != '0')
			source = std::string("#define GBUF ") + mode + "\n" + source;
#endif
		const auto text = std::make_shared<const std::string>(std::move(source));
		return { { text, "hifixi_zone", "vs", "vs_5_0", 0.1f }, { text, "hifixi_zone", "ps", "ps_5_0", 14.0f }, { text, "hifixi_zone", "ps_light", "ps_5_0", 14.0f } };
	}

	bool zone_renderer::init(ID3D12Device *device, std::string &why)
	{
		release();
		_device = device;
		using compile_fn = decltype(&D3DCompile);
		HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
		const auto compile = compiler != nullptr ? reinterpret_cast<compile_fn>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
		if (compile == nullptr)
		{
			why = "d3dcompiler_47.dll isn't there";
			return false;
		}
		const std::vector<shaderwarm::job> jobs = zone_shader_jobs(); // (vs, ps, ps_light)
		for (int k = 0; k < 3; ++k)
		{
			ID3DBlob *code = nullptr, *errors = nullptr;
			if (FAILED(shaderwarm::compile(compile, jobs[k], &code, &errors)))
			{
				why = std::string("the zone shader didn't compile: ") + (errors != nullptr ? static_cast<const char *>(errors->GetBufferPointer()) : "?");
				if (errors != nullptr)
					errors->Release();
				release();
				return false;
			}
			if (errors != nullptr)
				errors->Release();
			(k == 0 ? _vs : k == 1 ? _ps : _ps_light) = code;
		}

		D3D12_DESCRIPTOR_RANGE ranges[2] = { { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 4 }, { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 5 } };
		D3D12_ROOT_PARAMETER p[10] = {};
		p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
		p[0].Descriptor.ShaderRegister = 0;
		p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
		p[1].Constants.ShaderRegister = 1;
		p[1].Constants.Num32BitValues = 4;
		for (UINT i = 0; i < 4; ++i)
		{
			p[2 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
			p[2 + i].Descriptor.ShaderRegister = i;
		}
		for (UINT i = 0; i < 2; ++i)
		{
			p[6 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			p[6 + i].DescriptorTable.NumDescriptorRanges = 1;
			p[6 + i].DescriptorTable.pDescriptorRanges = &ranges[i];
			p[6 + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
		}
		// (the sun's shadows: their block, World FX's map copy; the pixel shader's only)
		p[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
		p[8].Descriptor.ShaderRegister = 2;
		p[8].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
		p[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
		p[9].Descriptor.ShaderRegister = 6;
		p[9].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
		D3D12_STATIC_SAMPLER_DESC s = {};
		// (anisotropic, a little toward the sharper level: an overlay's bigger textures keep their detail on ground seen
		// at a slant instead of blurring to a smaller level; the game's own one-level textures just alias less)
		s.Filter = D3D12_FILTER_ANISOTROPIC;
		s.MaxAnisotropy = 8;
		s.MipLODBias = -0.5f;
		s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		s.MaxLOD = D3D12_FLOAT32_MAX;
		s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
		const D3D12_ROOT_SIGNATURE_DESC rd = { 10, p, 1, &s, D3D12_ROOT_SIGNATURE_FLAG_NONE };
		using serialize_fn = decltype(&D3D12SerializeRootSignature);
		const auto serialize = reinterpret_cast<serialize_fn>(GetProcAddress(GetModuleHandleW(L"d3d12.dll"), "D3D12SerializeRootSignature"));
		ID3DBlob *blob = nullptr, *errors = nullptr;
		if (serialize == nullptr || FAILED(serialize(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
			FAILED(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&_root))))
		{
			why = "the zone's root signature couldn't be made";
			if (blob != nullptr)
				blob->Release();
			if (errors != nullptr)
				errors->Release();
			release();
			return false;
		}
		blob->Release();

		D3D12_HEAP_PROPERTIES hp = { D3D12_HEAP_TYPE_UPLOAD };
		D3D12_RESOURCE_DESC bd = {};
		bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		bd.Width = kSlotBytes * kFrames;
		bd.Height = 1;
		bd.DepthOrArraySize = 1;
		bd.MipLevels = 1;
		bd.SampleDesc.Count = 1;
		bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		const D3D12_RANGE none = { 0, 0 };
		if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&_ring))) ||
			FAILED(_ring->Map(0, &none, reinterpret_cast<void **>(&_mapped))))
		{
			why = "the zone's upload ring couldn't be made";
			release();
			return false;
		}
		make_breadcrumbs(device);
		return true;
	}

	ID3D12PipelineState *zone_renderer::pipeline(const draw_target &t, bool blended, int cull, bool door)
	{
		const uint64_t key = pipeline_key(t, blended, cull, door);
		const auto known = _pipelines.find(key);
		if (known != _pipelines.end())
			return known->second;
		D3D12_GRAPHICS_PIPELINE_STATE_DESC d;
		describe(t, blended, cull, door, d);
		ID3D12PipelineState *const pso = pipewarm::make_late(_device, d);
		_pipelines[key] = pso;
		return pso;
	}

	uint64_t zone_renderer::pipeline_key(const draw_target &t, bool blended, int cull, bool door)
	{
		return uint64_t(t.rtv_format) | uint64_t(t.dsv_format) << 8 | uint64_t(t.samples) << 16 | uint64_t(blended) << 24 | uint64_t(cull) << 25 |
			uint64_t(door) << 27 | uint64_t(t.light_rtv.ptr != 0) << 28;
	}

	void zone_renderer::make_pipelines(const pipewarm::formats &world)
	{
		draw_target t;
		t.rtv_format = world.world;
		t.dsv_format = world.depth;
		t.samples = world.samples;
		std::vector<pipewarm::group> groups;
		for (int light = world.samples > 1 ? 0 : 1; light >= 0; --light) // (no light split in a multisampled world)
		{
			t.light_rtv.ptr = SIZE_T(light); // (only whether there's one)
			pipewarm::group g;
			g.seconds = 3.0f;
			for (int door = 0; door < 2; ++door)
				for (int blended = 0; blended < 2; ++blended)
					for (int cull = 0; cull < 3; ++cull)
					{
						pipewarm::wanted w = { pipeline_key(t, blended != 0, cull, door != 0), {} };
						describe(t, blended != 0, cull, door != 0, w.desc);
						g.all.push_back(w);
					}
			groups.push_back(std::move(g));
		}
		pipewarm::make_all(_device, groups, _pipelines);
	}

	void zone_renderer::describe(const draw_target &t, bool blended, int cull, bool door, D3D12_GRAPHICS_PIPELINE_STATE_DESC &d) const
	{
		const bool light = t.light_rtv.ptr != 0;
		ID3DBlob *const ps = static_cast<ID3DBlob *>(light ? _ps_light : _ps);
		d = {};
		d.pRootSignature = _root;
		d.VS = { static_cast<ID3DBlob *>(_vs)->GetBufferPointer(), static_cast<ID3DBlob *>(_vs)->GetBufferSize() };
		d.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
		d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		d.NumRenderTargets = light ? 2 : 1;
		d.RTVFormats[0] = t.rtv_format;
		if (light)
		{
			d.RTVFormats[1] = light::kFormat;
			d.BlendState.IndependentBlendEnable = TRUE;
			// (a blended piece's colour goes over what's there; the light split keeps the surface under it)
			d.BlendState.RenderTarget[1].RenderTargetWriteMask = blended ? 0 : D3D12_COLOR_WRITE_ENABLE_ALL;
		}
		d.DSVFormat = t.dsv_format;
		d.SampleDesc.Count = t.samples;
		d.SampleMask = UINT_MAX;
		d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
		// (Direct3D 8's CULL CCW drops counter-clockwise triangles: Direct3D 12's back faces; CW for mirrored objects)
		d.RasterizerState.CullMode = cull == 0 ? D3D12_CULL_MODE_NONE : cull == 1 ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_FRONT;
		d.RasterizerState.DepthClipEnable = TRUE;
		d.RasterizerState.MultisampleEnable = t.samples > 1;
		// (the zone pass's blended pieces: no Z writes, ZBIAS 8; the doors pass sets only the blending, Z writes on, no bias)
		const bool zone_blended = blended && !door;
		d.RasterizerState.DepthBias = zone_blended ? kBlendedDepthBias : 0;
		d.RasterizerState.SlopeScaledDepthBias = zone_blended ? kBlendedSlopeBias : 0.0f;
		d.DepthStencilState.DepthEnable = TRUE;
		d.DepthStencilState.DepthWriteMask = zone_blended ? D3D12_DEPTH_WRITE_MASK_ZERO : D3D12_DEPTH_WRITE_MASK_ALL;
		d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
		D3D12_RENDER_TARGET_BLEND_DESC &b = d.BlendState.RenderTarget[0];
		b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
		if (blended)
		{
			// (Direct3D 8 blends alpha as it blends colour)
			b.BlendEnable = TRUE;
			b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_SRC_ALPHA;
			b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
			b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
		}
	}

	draw_stats zone_renderer::record(ID3D12GraphicsCommandList *list, const draw_target &t, const frame &f, const draw_options &o, uint64_t frame_number)
	{
		if (f.zone == nullptr || !f.zone->ready())
			return draw_stats();
		gpu_zone *const zones[2] = { f.zone, f.second != nullptr && f.second->ready() ? f.second : nullptr };
		// (environment 0 is the frame's own fields; the rest its envs)
		frame_env envs[kMaxEnvs];
		frame_env &own = envs[0];
		std::memcpy(own.sun_dir, f.sun_dir, 12);
		std::memcpy(own.sun, f.sun, 12);
		std::memcpy(own.sun_bump, f.sun_bump, 12);
		std::memcpy(own.ambient, f.ambient, 12);
		std::memcpy(own.ambient_bump, f.ambient_bump, 12);
		std::memcpy(own.fog, f.fog, 12);
		own.fog_start = f.fog_start;
		own.fog_end = f.fog_end;
		own.fog_scale = f.fog_scale;
		const uint32_t env_count = std::min(std::max(f.env_count, 1u), kMaxEnvs);
		for (uint32_t i = 1; i < env_count; ++i)
			envs[i] = f.envs[i];
		draw_pass p;
		p.view_proj = f.view_proj;
		p.camera = f.camera;
		p.envs = envs;
		p.env_count = env_count;
		p.lamps = f.lamps;
		p.lamp_count = f.lamp_count;
		p.no_bump = f.no_bump;
		p.zones = zones;
		p.zone_count = 2;
		return record(list, t, p, f.objects, f.count, o, frame_number);
	}

	draw_stats zone_renderer::record(ID3D12GraphicsCommandList *list, const draw_target &t, const draw_pass &p, const frame_object *objs, uint32_t count,
		const draw_options &o, uint64_t frame_number)
	{
		draw_stats st;
		if (_root == nullptr || p.view_proj == nullptr || p.camera == nullptr || p.envs == nullptr || p.env_count == 0)
			return st;
		auto zone_of = [&p](uint32_t i) -> gpu_zone * {
			gpu_zone *const z = i < p.zone_count ? p.zones[i] : nullptr;
			return z != nullptr && z->ready() ? z : nullptr;
		};

		// The pass into its slot of the upload ring
		const UINT64 slot = (frame_number % kFrames) * kSlotBytes;
		uint8_t *at = _mapped + slot;
		gpu_constants c = {};
		std::memcpy(c.view_proj, p.view_proj, sizeof(c.view_proj));
		c.options[0] = o.per_pixel ? 1.0f : 0.0f;
		std::memcpy(c.options + 1, p.camera, 12);
		c.tex_bias[0] = std::isfinite(o.texture_bias) ? o.texture_bias : 0.0f;
		c.tex_bias[1] = o.per_pixel ? g_parallax.load(std::memory_order_relaxed) : 0.0f;
		// (the pass's environments; any not filled are its first's)
		for (uint32_t i = 0; i < kMaxEnvs; ++i)
		{
			const frame_env &e = p.envs[i < p.env_count ? i : 0];
			gpu_env &g = c.envs[i];
			put3(g.sun_dir, e.sun_dir);
			put3(g.sun, e.sun);
			put3(g.sun_bump, e.sun_bump);
			put3(g.ambient, e.ambient);
			put3(g.ambient_bump, e.ambient_bump);
			const float span = e.fog_end - e.fog_start;
			put3(g.fog, e.fog, span > 1e-3f ? e.fog_scale / span : 1e-30f); // (no span: no fog)
			g.fog_end[0] = span > 1e-3f ? e.fog_end : 1e30f;
		}
		std::memcpy(at, &c, sizeof(c));
		const uint32_t objects = std::min(count, kMaxObjects), lamp_count = p.lamps != nullptr ? std::min(p.lamp_count, kMaxLamps) : 0;
		gpu_object *go = reinterpret_cast<gpu_object *>(at + kObjectsAt);
		for (uint32_t i = 0; i < objects; ++i)
		{
			const frame_object &fo = objs[i];
			std::memcpy(go[i].c, fo.world, sizeof(go[i].c));
			go[i].flags = fo.flags;
			go[i].model = fo.model;
			go[i].sway = fo.sway;
			go[i].env = (fo.env < kMaxEnvs ? fo.env : 0) | (fo.door_env < kMaxEnvs ? fo.door_env : 0) << 8;
			// (the game's 4 a byte each)
			go[i].lamps[0] = 0;
			for (uint32_t k = 0; k < 4; ++k)
				go[i].lamps[0] |= (fo.lamps[k] < lamp_count ? fo.lamps[k] : 255u) << (8 * k);
			go[i].lamps[1] = go[i].lamps[2] = go[i].lamps[3] = 0xFFFFFFFFu;
		}
		if (lamp_count != 0)
			std::memcpy(at + kLampsAt, p.lamps, size_t(lamp_count) * sizeof(frame_lamp));
		const D3D12_GPU_VIRTUAL_ADDRESS base = _ring->GetGPUVirtualAddress() + slot;
		// The sun's shadows and the lamps' glow (sun_shadows.hpp): World FX's last frame's block, looked up per pixel
		// however the piece's light is worked out; its buffer (when it has one: lamps without a cube have none) held for
		// this list (the reference handed to retire once bound)
		sun::block shadows;
		const bool shadowed = sun::latest(_device, shadows);
		const sun::gpu_block ssc = sun::constants_for(shadowed, shadows, float(frame_number % 64) / 64.0f * 0.618034f);
		std::memcpy(at + kShadowAt, &ssc, sizeof(ssc));
		st.shadowed = (ssc.mode[2] & sun::kHasSun) != 0;
		st.lamps = (ssc.mode[2] & sun::kHasLamps) != 0;

		// (the breadcrumbs, when Direct3D has WriteBufferImmediate: the frame number's low 16 bits, the draw's below; and
		// the setup's steps before the first draw in word 2, as the GPU's command processor passes them: 0.63's reports
		// stopped there, the first draw's start never written)
		ID3D12GraphicsCommandList2 *l2 = nullptr;
		if (_crumbs != nullptr && FAILED(list->QueryInterface(IID_PPV_ARGS(&l2))))
			l2 = nullptr;
		const uint32_t tag = uint32_t(frame_number & 0xFFFFu) << 16;
		const D3D12_GPU_VIRTUAL_ADDRESS crumb_va = _crumbs != nullptr ? _crumbs->GetGPUVirtualAddress() : 0;
		auto step = [&](uint32_t s) {
			if (l2 == nullptr)
				return;
			D3D12_WRITEBUFFERIMMEDIATE_PARAMETER wb = { crumb_va + 8, tag | s };
			D3D12_WRITEBUFFERIMMEDIATE_MODE wm = D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_IN;
			l2->WriteBufferImmediate(1, &wb, &wm);
		};
		_building.clear();
		step(kStepBegun);

		// Targets, heaps, root
		const D3D12_CPU_DESCRIPTOR_HANDLE rtvs[2] = { t.rtv, t.light_rtv };
		list->OMSetRenderTargets(t.light_rtv.ptr != 0 ? 2 : 1, rtvs, FALSE, &t.dsv);
		const D3D12_VIEWPORT vp = { t.offset, t.offset, t.width, t.height, 0.0f, 1.0f };
		const D3D12_RECT sc = { 0, 0, LONG(t.width), LONG(t.height) };
		list->RSSetViewports(1, &vp);
		list->RSSetScissorRects(1, &sc);
		list->SetGraphicsRootSignature(_root);
		list->SetGraphicsRootConstantBufferView(0, base);
		list->SetGraphicsRootShaderResourceView(4, base + kObjectsAt);
		list->SetGraphicsRootShaderResourceView(5, base + kLampsAt);
		list->SetGraphicsRootConstantBufferView(8, base + kShadowAt);
		list->SetGraphicsRootShaderResourceView(9, shadowed && shadows.buffer != nullptr ? shadows.buffer->GetGPUVirtualAddress() : base);
		retire::later(shadows.buffer); // (nullptr: nothing)
		list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		step(kStepTargets);

		// The objects in the game's order, each one's pieces in file order (blended ones where they come)
		ID3D12PipelineState *bound = nullptr;
		gpu_zone *bound_zone = nullptr;
		for (uint32_t i = 0; i < objects; ++i)
		{
			const frame_object &fo = objs[i];
			gpu_zone *const z = zone_of(fo.zone);
			if (z == nullptr || fo.model >= z->data().models.size())
			{
				st.skipped++;
				continue;
			}
			// (the zone's data or the second map's: its heap and buffers, when the object's are another's than the last's)
			if (z != bound_zone)
			{
				ID3D12DescriptorHeap *heaps[] = { z->heap() };
				list->SetDescriptorHeaps(1, heaps);
				list->SetGraphicsRootShaderResourceView(2, z->vertices()->GetGPUVirtualAddress());
				list->SetGraphicsRootShaderResourceView(3, z->indices()->GetGPUVirtualAddress());
				if (bound_zone == nullptr)
					step(kStepHeap);
				bound_zone = z;
			}
			const zm::zone &d = z->data();
			const bool door = (fo.flags & kDoor) != 0;
			st.objects++;
			const zm::model &mo = d.models[fo.model];
			for (uint32_t k = mo.first_piece; k < mo.first_piece + mo.pieces; ++k)
			{
				const zm::piece &pc = d.pieces[k];
				const bool blended = (pc.bits & zm::kBlended) != 0;
				const int cull = (pc.bits & zm::kTwoSided) != 0 ? 0 : (fo.flags & zm::kMirrored) != 0 ? 2 : 1;
				ID3D12PipelineState *const pso = pipeline(t, blended, cull, door);
				if (pso == nullptr)
					continue;
				if (pso != bound)
				{
					const bool first = bound == nullptr;
					list->SetPipelineState(bound = pso);
					if (first)
						step(kStepPipeline);
				}
				// (doors take the fixed-function path, never the bump shader; their bit-28 pieces the door's environment)
				// (M9: the texture pack's height for the piece's texture, per pixel only and where a normal map would be used:
				// gpu_zone::height_srv, a null handle when there's none, heights are off or compare is on. kMapped stays as
				// it is (the highlight follows it); kBump too)
				float relief = 0.0f;
				const D3D12_GPU_DESCRIPTOR_HANDLE height = o.per_pixel && !door && !p.no_bump ? z->height_srv(pc.texture, &relief) : D3D12_GPU_DESCRIPTOR_HANDLE {};
				const bool pack_relief = height.ptr != 0;
				const uint32_t flags = (pc.normal_map != zm::kNone && mo.bump && !door && !p.no_bump ? kBump : 0) | ((fo.flags & zm::kAlphaTested) != 0 ? kTested : 0) |
					(door && (pc.bits & zm::kDoorsEnv) != 0 ? kDoorEnv : 0) | (pc.normal_map != zm::kNone && !door && !p.no_bump ? kMapped : 0) |
					(blended ? kBlended : 0) | (pack_relief ? kPackRelief : 0) | (blended && door ? kOverDepth : 0);
				uint32_t relief_bits = 0;
				if (pack_relief)
					std::memcpy(&relief_bits, &relief, 4);
				const uint32_t dc[4] = { i, pc.first_index, flags, relief_bits };
				list->SetGraphicsRoot32BitConstants(1, 4, dc, 0);
				// (the texture pack's view once its word says drawn: gpu_zone::texture_srv; whether it was, for the breadcrumbs)
				bool pack = false;
				list->SetGraphicsRootDescriptorTable(6, z->texture_srv(pc.texture, &pack));
				list->SetGraphicsRootDescriptorTable(7, pack_relief ? height : z->normal_srv(pc.normal_map));
				// (the breadcrumbs: begun before draw n, then draw n finished)
				const uint32_t crumb = tag | (st.draws & 0xFFFFu);
				D3D12_WRITEBUFFERIMMEDIATE_PARAMETER wb = { crumb_va, crumb };
				D3D12_WRITEBUFFERIMMEDIATE_MODE wm = D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_IN;
				if (l2 != nullptr)
					l2->WriteBufferImmediate(1, &wb, &wm);
				list->DrawInstanced(pc.triangles * 3, 1, 0, 0);
				if (l2 != nullptr)
				{
					wb.Dest = crumb_va + 4;
					wm = D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_OUT;
					l2->WriteBufferImmediate(1, &wb, &wm);
					piece_note n;
					n.object = i;
					n.model = fo.model;
					n.piece = k - mo.first_piece;
					n.first_index = pc.first_index;
					n.triangles = pc.triangles;
					n.flags = flags;
					n.object_flags = fo.flags;
					n.texture = pc.texture;
					n.normal_map = pc.normal_map;
					n.pack = pack;
					n.relief = pack_relief;
					n.lamps = go[i].lamps[0];
					n.zone = fo.zone;
					std::memcpy(n.name, mo.name, sizeof(n.name));
					n.at[0] = fo.world[3];
					n.at[1] = fo.world[7];
					n.at[2] = fo.world[11];
					_building.push_back(n);
				}
				st.draws++;
				st.triangles += pc.triangles;
			}
		}
		if (l2 != nullptr)
		{
			// (this frame's pieces and lamps kept, to name a breadcrumb)
			std::lock_guard<std::mutex> lock(_notes_mutex);
			frame_note &fn = _notes[(frame_number & 0xFFFFu) % kNotedFrames];
			fn.tag = uint32_t(frame_number & 0xFFFFu);
			fn.per_pixel = o.per_pixel;
			fn.pieces.swap(_building);
			fn.lamps.assign(p.lamps, p.lamps + lamp_count);
			l2->Release();
		}
		_building.clear();
		return st;
	}
}
