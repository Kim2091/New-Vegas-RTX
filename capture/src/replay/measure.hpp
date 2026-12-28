// Measures, for one draw at a time and on the pixels it really covers, which of its inputs its colour and alpha come from:
// the draw is repeated with one input changed, and the pixel shader's output is compared. See docs/frame-tools.md.
#pragma once
#include <string>
#include <vector>
#include "player.hpp"

class Measure
{
public:
	explicit Measure(Player& p) : p_(p) {}
	// Call it after Player::set_state(d) and before Player::draw(d). It leaves targets and depth as they were, and puts
	// the state back. Returns one JSON object without the closing brace, or an empty string for a draw it cannot measure.
	std::string run(const framecap::Draw& d);

	// The pixels the last measured draw covered, in its render target.
	std::vector<uint8_t> covered;
	uint32_t width = 0, height = 0, covered_count = 0;

private:
	struct Image { std::vector<float> px; };     // rgba, the measured rectangle only
	Player& p_;
	struct Targets { IDirect3DSurface9 *probe = nullptr, *flat = nullptr; };
	std::map<uint64_t, Targets> targets_;
	std::map<uint64_t, std::pair<IDirect3DSurface9*, IDirect3DSurface9*>> readers_;   // small target and its memory copy, by size
	std::map<uint32_t, IDirect3DPixelShader9*> lookups_;
	std::map<uint32_t, std::pair<IDirect3DVertexShader9*, int>> passers_;   // vertex shader blob -> shader that also hands the raw UV on, and in which texcoord
	std::map<uint32_t, IDirect3DVertexDeclaration9*> decls_;
	std::map<uint32_t, IDirect3DBaseTexture9*> plain_[2];  // one black and one white texel, by resource kind
	Targets now_;
	RECT rect_{};
	std::vector<uint8_t> mask_;                 // covered pixels of rect_

	bool render(const framecap::Draw& d, D3DCOLOR background, Image& out);
	bool read(const RECT& r, Image& out);
	IDirect3DPixelShader9* lookup(uint32_t major, uint32_t texcoord, bool zw, uint32_t sampler);
	IDirect3DBaseTexture9* plain(uint32_t kind, bool white);
	std::string difference(const Image& a, const Image& b);
	double lost_light(const Image& a, const Image& b);
	double detail_match(const Image& a, const Image& b, double* detail_a = nullptr);
};
