#pragma once

// The native character renderer's drawing: a frame's character models (charframe.hpp) recorded onto a command list,
// into the world's target and depth, as the game draws them (research/ffxi-re/notes-characters.md "Materials",
// "Lighting", "For a native character renderer" part 2):
//
//   skinning      in the vertex shader from the frame's palette rows (02F1D0: one-bone (x y z 1) M[b], two-bone
//                 (x1 y1 z1 w1) M[a] + (x2 y2 z2 w2) M[b]; the mirrored half with the mirrored bones, flipped by axis)
//   lighting      Direct3D 8's fixed function per vertex, as the game sets it: up to 4 directional lights (the
//                 actor's, 0CB4E0) and AMBIENT, both times the material's light scale (dword 4); the material diffuse
//                 0.5 and ambient the actor colour / 128 (its bytes in the game's order: byte 0 to red); clamped
//   texturing     stage 0 MODULATE2X(texture, lit), alpha MODULATE2X(texture, TFACTOR); stage 1 MODULATE2X(current,
//                 TFACTOR), alpha MODULATE4X(current, TFACTOR) (TFACTOR = the global colour factor, alpha 0x80);
//                 each stage clamped; alpha test GREATER 0x45 (not for a shine material: its alpha always passes);
//                 linear fog by view depth
//   states        no blending, Z LESSEQUAL with writes, no culling; hide groups the model's meshes switch on skipped
//   see-through   the model drawn alone into a private target T (cleared to 0) with the world's depth (test and
//                 write), then T laid over the world: rgb MODULATE2X(T, actor colour), alpha MODULATE2X(T, actor
//                 alpha), SRCALPHA / INVSRCALPHA, no depth
//
// Option: per-pixel lighting (the same lights at each pixel, the normal interpolated).
//
// Lamps (char_options::lamps: the native zone's frame's, as the zone is lit by them): each model is lit by up to
// kModelLamps of them whose range reaches its bones' box, as point lights the way the zone's are (1 / (a2 d^2), fading
// to none over the outer 40% of the range), per vertex or per pixel as the rest. The game's own lamp light for the
// actor (0CB4E0: its strongest lamp turned into a directional light from the lamp) is then left out where it's one of
// those: a light slot that points from the model's root to one of its lamps, and isn't the sun's. Without the zone's
// lamps (the game drew the zone, or it's stale) the game's slots stand as they are.
//
// Motion (for FSR, src/upscale): with a motion target (char_target::motion_rtv, R16G16B16A16_FLOAT) the opaque models
// also write, at each pixel, how far that point moved in the world since the last frame (this frame's skinning less
// the last frame's: the same model and instance in the last frame's record, its palette still in the cache's ring)
// and its view depth: xyz the move (yalms), w the depth. A model not in the last frame (or its skeleton changed) moved
// nowhere of its own.
//
// En-spells (record_enspells, after the opaque models): HiFi XI's own effect on a model's blades (cache::mesh_view's
// os2::blade) while it has one (model_entry::enspell, one of the eight elements); not the game's. The blade's mesh
// drawn again a little swollen with the element's surface on it (fire climbing, frost, wind streaks, glowing cracks,
// crackling lines, flowing caustics, a warm glow, a smouldering dark), and the element's sprites round it (flames and
// embers; sparkles, motes and ice shards; wisps on helices; circling rocks and dust; arcs and sparks; falling drops, a
// stream and bubbles; stars, motes and rays; smoke and wisps). Stateless: every sprite's place and age follow from the
// time and its number, so nothing is kept between frames. Premultiplied onto the world's target (ONE, INVSRCALPHA,
// colour only: glows add, smoke and stone cover), depth tested against it, nothing written to depth.
//
// Cloth (type-1 meshes, os2.hpp mesh::cloth): drawn as any mesh, its own instance's rows being the game's simulated
// vertices that frame (charmodel hands them over), so it is lit, fogged, shadowed and moves (FSR) as the rest.
//
// Extra passes (research/ffxi-re/notes-actor-extras.md 2; model_entry::passes, set from actor +0x734 by the game's
// effect schedulers): each of the model's meshes drawn again, added (SRCALPHA, ONE, alpha too), depth tested, none
// written, no alpha test, fogged:
//   overlay  (025C40) a texture of the effect's mapped by the normal (the world normal's x, y x 0.5 + 0.5, plus a
//            scrolling offset), x2, then x2 by its factor: the glow of two-hour abilities, songs, level-ups
//   cloak    (025330, see-through models only: record_model with the scene's copy) the scene as it was before the
//            model, sampled at the pixel's own screen place shifted through PROJECTION, x the factor whose alpha is
//            0x80 less the actor's: a shimmer of what's behind over a fading body (warp-outs, summonings)
// Both are drawn after the model's meshes (the game draws them mesh by mesh: with the depth test and nothing written
// it comes to the same).
//
// Vertices, corners and palette rows are read in the vertex shader (descriptor table, root SRV), so nothing of the
// input assembler's is touched. record_*() set the targets, viewport, heaps, root signature and pipelines and leave
// them so (putting the list's own back is the caller's).

#include <d3d12.h>
#include "charframe.hpp"
#include "shine.hpp"
#include "../host/pipewarm.hpp"
#include <cstdint>
#include <string>
#include <unordered_map>

namespace hifi::chars
{
	constexpr DXGI_FORMAT kMotionFormat = DXGI_FORMAT_R16G16B16A16_FLOAT; // (the motion target's)
	struct char_target
	{
		D3D12_CPU_DESCRIPTOR_HANDLE rtv = {}, dsv = {};
		DXGI_FORMAT rtv_format = DXGI_FORMAT_UNKNOWN, dsv_format = DXGI_FORMAT_UNKNOWN;
		UINT samples = 1;
		float width = 0.0f, height = 0.0f;
		float offset = 0.5f; // (dgVoodoo's half-pixel for Direct3D 8's pixel centres)
		D3D12_CPU_DESCRIPTOR_HANDLE motion_rtv = {}; // (the opaque models' motion target, or none)
		DXGI_FORMAT motion_format = DXGI_FORMAT_UNKNOWN;
		D3D12_CPU_DESCRIPTOR_HANDLE light_rtv = {};  // (the opaque models' light split: light_split.hpp; or none)
	};

	// A lamp of the native zone's frame (zone/frame.hpp's frame_lamp, the same layout: main.cpp hands them over)
	struct char_lamp
	{
		float pos[3];
		float range;
		float colour[3];
		float attenuation2;
	};
	constexpr uint32_t kFrameLamps = 64; // (zone/frame.hpp's kMaxLamps)
	constexpr uint32_t kModelLamps = 4;  // a model's own (the shader's)

	struct char_options
	{
		bool per_pixel = false;
		bool detail = false;    // the detail maps (tex::make_detail), per pixel only ([chars] detail)
		float texture_bias = 0.0f; // the texture pack's textures' mip bias (FSR, pack on; inject::set_texture_bias): pack textures only
		bool sun_known = false; // sun: toward the zone's sun (world), for the light split's share
		float sun[3] = {};
		float sun_fade = 1.0f;  // the share of the sun the zone's lit by (zone::horizon_fade): the models' sun light the same
		uint32_t lamp_count = 0; // the zone's lamps (0: none known; the game's own lamp light then)
		char_lamp lamps[kFrameLamps] = {};
		shine_look shine;        // the parts the game marks shiny (shine.hpp), per pixel only
		D3D12_GPU_DESCRIPTOR_HANDLE cubes = {}; // the surroundings' two cubes' views (the cache's heap; null views without: has_cubes)
		bool has_cubes = false;
	};

	struct char_stats
	{
		uint32_t models = 0, draws = 0, triangles = 0;
		uint32_t not_ready = 0, hidden = 0, untextured = 0; // groups (or models, not ready) left out
		uint32_t overlays = 0, cloaks = 0;                  // models drawn with their extra passes
		uint32_t pack_draws = 0;                            // draws with the texture pack's view bound (record_casters: never)
		uint32_t relief_draws = 0;                          // (M9) draws with the pack's height bound as relief (flags 4)
	};

	class char_renderer
	{
	public:
		char_renderer() = default;
		char_renderer(const char_renderer &) = delete;
		char_renderer &operator=(const char_renderer &) = delete;
		~char_renderer();

		bool init(ID3D12Device *device, std::string &why);
		bool ready() const { return _root != nullptr; }
		void release();
		// Every pipeline it draws with into a world of these formats (after init, before its first draw; pipewarm.hpp)
		void make_pipelines(const pipewarm::formats &world);

		// The frame's opaque models HiFi XI draws (kNative), each with its meshes ready, into the target. The
		// constants go into the upload ring's slot for the frame's seq.
		char_stats record_opaque(ID3D12GraphicsCommandList *list, const char_target &t, const frame &f, const char_options &o);
		// One model into `t` as it is (the see-through path's first half: the caller has bound T's view as t.rtv and
		// cleared it), its extra passes after it; `scene` a view (the cache's heap) of the scene's copy for its cloak (none:
		// no cloak drawn)
		char_stats record_model(ID3D12GraphicsCommandList *list, const char_target &t, const frame &f, uint32_t model, const char_options &o,
			D3D12_GPU_DESCRIPTOR_HANDLE scene = {});
		// The frame's models HiFi XI draws (kNative, opaque and see-through), depth only, into a sun shadow map (`dsv`, D32,
		// size texels square, already cleared) seen through world_to_clip: the same skinning and alpha test, no colour.
		// Its constants and models go into the slot's second half (the frame's own draw may still read the first).
		char_stats record_casters(ID3D12GraphicsCommandList *list, const frame &f, const float world_to_clip[16], D3D12_CPU_DESCRIPTOR_HANDLE dsv, uint32_t size);
		// T (an SRV of it in `srv`, a descriptor of the cache's heap) laid over the world's target as the game does
		void record_composite(ID3D12GraphicsCommandList *list, const char_target &world, D3D12_GPU_DESCRIPTOR_HANDLE srv, uint32_t colour);
		// The frame's opaque models' en-spell effects (models with enspell set and a blade among their meshes) into the
		// target, at `seconds` (any clock: only its steps are seen)
		char_stats record_enspells(ID3D12GraphicsCommandList *list, const char_target &t, const frame &f, double seconds);

	private:
		bool begin(ID3D12GraphicsCommandList *list, const char_target &t, const frame &f, const char_options &o);
		D3D12_GPU_VIRTUAL_ADDRESS write_frame(const frame &f, const char_options &o, const float view_proj[16], uint32_t part);
		void draw_model(ID3D12GraphicsCommandList *list, const char_target &t, const frame &f, uint32_t model, char_stats &st, const frame *last = nullptr,
			int pass = 0, D3D12_GPU_DESCRIPTOR_HANDLE texture = {}, bool allow_pack = true);
		// The extra passes of models [from, to) (opaque: overlays; one see-through model: its overlay and cloak), RT 0 alone
		void draw_passes(ID3D12GraphicsCommandList *list, const char_target &t, const frame &f, uint32_t from, uint32_t to, D3D12_GPU_DESCRIPTOR_HANDLE scene, char_stats &st);
		ID3D12PipelineState *pipeline(const char_target &t, int kind);
		static uint64_t pipeline_key(const char_target &t, int kind);
		void describe(const char_target &t, int kind, D3D12_GRAPHICS_PIPELINE_STATE_DESC &d) const;

		ID3D12Device *_device = nullptr;
		ID3D12RootSignature *_root = nullptr;
		void *_vs = nullptr, *_ps = nullptr, *_cvs = nullptr, *_cps = nullptr, *_cps_ms = nullptr, *_sps = nullptr; // (ID3DBlob)
		void *_ps_motion = nullptr; // (ID3DBlob: the model's pixel shader with its motion as well)
		void *_ps_light = nullptr, *_ps_light_motion = nullptr; // (... with the light split; with both)
		void *_ps_overlay = nullptr, *_ps_cloak = nullptr; // (ID3DBlob: the extra passes)
		ID3D12RootSignature *_en_root = nullptr; // (the en-spells': 32 constants, the palette, the mesh)
		void *_en_svs = nullptr, *_en_sps = nullptr, *_en_pvs = nullptr, *_en_pps = nullptr; // (ID3DBlob: shell, sprites)
		ID3D12PipelineState *_shadow_pso = nullptr; // (depth only, D32: made in init, not under the injection's mutex)
		ID3D12Resource *_ring = nullptr; // upload: kFrames slots, each two halves of the frame's constants and its models' (its draw; its shadow)
		uint8_t *_mapped = nullptr;
		bool _shadowed = false; // (the last begin applied the sun's shadows: src/render/sun_shadows.hpp)
		bool _lamps = false;    // (... and added World FX's lamp glow: the same block's lamps)
		std::unordered_map<uint64_t, ID3D12PipelineState *> _pipelines;
	};

	// The aura ring of a see-through model (research/ffxi-re/notes-world-passes.md 3; model_entry::aura), drawn between
	// the model into T and T's composite, as the game draws 038A80 and 038E10 between its parts and 01D3B0: T drawn down
	// into a 256 x 256 target of its own (038A80: colour and alpha the texture's), then each copy but the last over the
	// world's target, the whole 256 x 256 stretched over it moved by the copy's offset in pixels (038E10: DIFFUSE x TEXTURE
	// x 2, alpha DIFFUSE x TEXTURE x 4, ALPHATEST GREATER 0, SRCALPHA / INVSRCALPHA, no depth), then the last at no
	// offset, unblended, ALPHATEST GREATER 0x60, the texture's colour and alpha (the solid low-resolution body). Its own
	// root signature and pipelines (the world's format, one sample: a multisampled world gets no aura).
	class aura_ring
	{
	public:
		aura_ring() = default;
		aura_ring(const aura_ring &) = delete;
		aura_ring &operator=(const aura_ring &) = delete;
		~aura_ring();

		bool init(ID3D12Device *device, std::string &why);
		void release();
		void make_pipelines(const pipewarm::formats &world); // (as char_renderer's)
		// The model's aura over `world` (its rtv in the state RENDER_TARGET), from T (t_srv, single-sampled, readable by a
		// pixel shader) in `heap`; its 256 x 256 target's view goes into `slot` (cpu, gpu: a descriptor of that heap).
		// False when nothing was drawn (no aura, a multisampled world, what it needs not made); the list's targets,
		// viewport, root signature and pipeline are left as it set them.
		bool record(ID3D12GraphicsCommandList *list, const char_target &world, ID3D12DescriptorHeap *heap, D3D12_GPU_DESCRIPTOR_HANDLE t_srv,
			D3D12_CPU_DESCRIPTOR_HANDLE slot_cpu, D3D12_GPU_DESCRIPTOR_HANDLE slot_gpu, const model_entry &m);

	private:
		ID3D12PipelineState *pipeline(DXGI_FORMAT format, int kind);
		static uint64_t pipeline_key(DXGI_FORMAT format, int kind) { return uint64_t(format) | uint64_t(kind) << 32; }
		void describe(DXGI_FORMAT format, int kind, D3D12_GRAPHICS_PIPELINE_STATE_DESC &d) const;

		ID3D12Device *_device = nullptr;
		ID3D12RootSignature *_root = nullptr;
		void *_vs = nullptr, *_ps_copy = nullptr, *_ps_ring = nullptr, *_ps_solid = nullptr; // (ID3DBlob)
		ID3D12Resource *_target = nullptr; // (256 x 256, the world's format)
		ID3D12DescriptorHeap *_rtv = nullptr;
		DXGI_FORMAT _format = DXGI_FORMAT_UNKNOWN;
		D3D12_RESOURCE_STATES _state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
		std::unordered_map<uint64_t, ID3D12PipelineState *> _pipelines;
	};
}
