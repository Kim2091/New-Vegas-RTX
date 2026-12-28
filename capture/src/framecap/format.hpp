// The frame recording (.framecap): whole D3D9 frames in one file, with everything each draw used.
//
// A file is a header and then chunks, in the order things happened:
//   header: "FRAMECAP", u32 version, u32 length of the schema text, the schema text
//   chunk:  u32 tag, u32 payload size, payload
// A Blob chunk holds a u32 id, a u32 kind and raw bytes. Every other record names its data by blob id, and equal
// data is stored once. Blob 0 means "none". The last chunk is End; a file without it was cut short.
//
// The schema text lists the fields of every record, made from the same lists as the structs below. The Python reader
// (tools/framecap/framecap.py) takes the layout from it, so the two cannot drift apart.
#pragma once
#include <cstdint>
#include <string>

namespace framecap
{
	constexpr char kMagic[8] = { 'F', 'R', 'A', 'M', 'E', 'C', 'A', 'P' };
	constexpr uint32_t kVersion = 1;

	enum Tag : uint32_t { TagBlob = 1, TagInfo, TagResource, TagContent, TagDraw, TagClear, TagStretch, TagColorFill, TagPresent, TagNote, TagEnd };

	enum BlobKind : uint32_t
	{
		BlobVertices = 1, BlobIndices, BlobTexture, BlobVs, BlobPs, BlobDecl, BlobConstants, BlobRenderStates, BlobSamplers,
		BlobStages, BlobTransforms, BlobFixed, BlobRects
	};

	enum ResourceKind : uint32_t { ResTexture = 1, ResCube, ResVolume, ResSurface };
	enum ResourceFlags : uint32_t { ResBackBuffer = 1 };

	// Why a resource's contents are what they are. Anything but Ok has no blob: the file never holds guessed data.
	enum ContentStatus : uint32_t
	{
		ContentOk = 0,
		ContentDefaultPool = 1,   // a default-pool texture that the CPU may not read, and no upload to it was seen
		ContentDepth = 2,         // a depth buffer
		ContentFormat = 3,        // a format this recorder has no size for
		ContentFailed = 4,        // the device refused the read
	};

	constexpr uint32_t kRenderStates = 210, kSamplers = 21, kSamplerStates = 14, kStages = 8, kStageStates = 33, kStreams = 16;
	constexpr uint32_t kTransforms = 14;    // view, projection, texture 0-7, world 0-3
	constexpr uint32_t kUnread = 0xfeedfaceu;   // a state the device did not return
	// Sampler slots 0-15 are the pixel shader's, 16 the displacement map, 17-20 the vertex shader's.

#define FC_RESOURCE(F) F(u32, id, 1) F(u32, kind, 1) F(u32, width, 1) F(u32, height, 1) F(u32, depth, 1) F(u32, levels, 1) \
	F(u32, format, 1) F(u32, usage, 1) F(u32, pool, 1) F(u32, ms_type, 1) F(u32, ms_quality, 1) F(u32, flags, 1) F(u32, pointer, 1)

	// Contents of a resource from this point of the file on: all levels (and cube faces, face by face), rows packed.
	// Render targets hold level 0 only, and appear once, with what they held when the recording first used them.
#define FC_CONTENT(F) F(u32, resource, 1) F(u32, blob, 1) F(u32, status, 1) F(u32, face_level, 1)

	// A draw with the device's state at that moment. rt_sub and ds_sub are face * 256 + level.
	// index_min and index_max are the vertices the indices really use; the stream blobs hold just those.
#define FC_DRAW(F) F(u32, frame, 1) F(u32, number, 1) F(u32, call, 1) F(u32, prim_type, 1) F(u32, prim_count, 1) F(i32, base_vertex, 1) \
	F(u32, min_index, 1) F(u32, num_vertices, 1) F(u32, start, 1) F(u32, index_blob, 1) F(u32, index_format, 1) F(u32, index_pointer, 1) \
	F(u32, index_min, 1) F(u32, index_max, 1) F(u32, vs, 1) F(u32, ps, 1) F(u32, vs_pointer, 1) F(u32, ps_pointer, 1) F(u32, decl, 1) \
	F(u32, fvf, 1) F(u32, vs_f, 1) F(u32, vs_i, 1) F(u32, vs_b, 1) F(u32, ps_f, 1) F(u32, ps_i, 1) F(u32, ps_b, 1) \
	F(u32, render_states, 1) F(u32, samplers, 1) F(u32, stages, 1) F(u32, transforms, 1) F(u32, fixed, 1) F(u32, viewport, 4) \
	F(f32, depth_range, 2) F(i32, scissor, 4) F(u32, rt, 4) F(u32, rt_sub, 4) F(u32, ds, 1) F(u32, ds_sub, 1) F(u32, texture, 21) \
	F(u32, stream_blob, 16) F(u32, stream_stride, 16) F(u32, stream_freq, 16) F(u32, stream_offset, 16) F(u32, stream_first, 16) \
	F(u32, stream_pointer, 16)

#define FC_CLEAR(F) F(u32, frame, 1) F(u32, number, 1) F(u32, flags, 1) F(u32, color, 1) F(f32, z, 1) F(u32, stencil, 1) F(u32, rect_count, 1) \
	F(u32, rects, 1) F(u32, viewport, 4) F(f32, depth_range, 2) F(i32, scissor, 4) F(u32, scissor_enable, 1) F(u32, rt, 4) F(u32, rt_sub, 4) \
	F(u32, ds, 1) F(u32, ds_sub, 1)

#define FC_STRETCH(F) F(u32, frame, 1) F(u32, number, 1) F(u32, src, 1) F(u32, src_sub, 1) F(u32, has_src_rect, 1) F(i32, src_rect, 4) \
	F(u32, dst, 1) F(u32, dst_sub, 1) F(u32, has_dst_rect, 1) F(i32, dst_rect, 4) F(u32, filter, 1)

#define FC_COLORFILL(F) F(u32, frame, 1) F(u32, number, 1) F(u32, resource, 1) F(u32, sub, 1) F(u32, has_rect, 1) F(i32, rect, 4) F(u32, color, 1)

	// The end of a frame. blob holds the back buffer as the device had it just before Present: the picture to compare with.
#define FC_PRESENT(F) F(u32, frame, 1) F(u32, resource, 1) F(u32, blob, 1) F(u32, status, 1)

#define FC_END(F) F(u32, chunks, 1) F(u32, blobs, 1) F(u32, draws, 1) F(u32, frames, 1)

	using u32 = uint32_t;
	using i32 = int32_t;
	using f32 = float;
#define FC_FIELD(type, name, count) type name[count];
#define FC_TEXT(type, name, count) " " #name ":" #type ":" #count
	struct Resource { FC_RESOURCE(FC_FIELD) };
	struct Content { FC_CONTENT(FC_FIELD) };
	struct Draw { FC_DRAW(FC_FIELD) };
	struct Clear { FC_CLEAR(FC_FIELD) };
	struct Stretch { FC_STRETCH(FC_FIELD) };
	struct ColorFill { FC_COLORFILL(FC_FIELD) };
	struct Present { FC_PRESENT(FC_FIELD) };
	struct End { FC_END(FC_FIELD) };

	// D3DMATERIAL9, D3DLIGHT9 with its index, clip planes: the fixed-function state that is no render state.
	struct FixedLight { u32 index; u32 light[26]; };
	struct Fixed { u32 material[17]; f32 clip_planes[6][4]; u32 light_count; FixedLight lights[8]; };

	inline std::string schema()
	{
		return std::string("3 Resource") + FC_RESOURCE(FC_TEXT) + "\n4 Content" + FC_CONTENT(FC_TEXT) + "\n5 Draw" + FC_DRAW(FC_TEXT) +
			"\n6 Clear" + FC_CLEAR(FC_TEXT) + "\n7 Stretch" + FC_STRETCH(FC_TEXT) + "\n8 ColorFill" + FC_COLORFILL(FC_TEXT) +
			"\n9 Present" + FC_PRESENT(FC_TEXT) + "\n11 End" + FC_END(FC_TEXT) + "\n";
	}

	// The size of one row of blocks and the number of rows of a surface. False for a format that has no known size.
	bool surface_layout(uint32_t format, uint32_t width, uint32_t height, uint32_t& row_bytes, uint32_t& rows);
}
