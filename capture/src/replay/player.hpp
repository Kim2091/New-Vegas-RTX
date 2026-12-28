// Plays the events of a frame recording on a D3D9 device.
#pragma once
#include <windows.h>
#include <d3d9.h>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include "capture_file.hpp"

class Player
{
public:
	Player(CaptureFile& file, IDirect3DDevice9* dev) : file(file), dev(dev) {}

	CaptureFile& file;
	IDirect3DDevice9* dev;
	std::string shader_dir;                      // <blob id>.shader files here replace the recording's shaders
	uint32_t back_width = 0, back_height = 0;    // the recorded screen
	bool remix_filters = false;                  // draws into the screen-sized targets take the filter the Remix runtime forces
	std::map<std::string, uint32_t> problems;    // what could not be replayed as recorded, with counts

	void begin_pass();                           // before playing the events once more
	void content(const framecap::Content& c);
	void clear(const framecap::Clear& c);
	void stretch(const framecap::Stretch& s);
	void fill(const framecap::ColorFill& f);
	void set_state(const framecap::Draw& d);     // everything but the draw call
	void draw(const framecap::Draw& d);          // the draw call alone
	void forget_state();                         // after code outside the player changed device state

	IDirect3DSurface9* surface(uint32_t id, uint32_t sub);   // a new reference, null for 0
	IDirect3DBaseTexture9* texture(uint32_t id);             // borrowed
	bool unreadable(uint32_t id) const { return unreadable_.count(id) != 0; }
	const framecap::Resource& resource(uint32_t id) const { return file.resources.at(id); }
	void set_render_state(DWORD state, DWORD value);
	// The index buffer data of a draw, starting at vertex 0 of its stream blobs, and the vertex buffer of a blob.
	IDirect3DVertexBuffer9* vertex_buffer(uint32_t blob, uint32_t want);
	std::vector<uint8_t> indices(const framecap::Draw& d);
	void problem(const std::string& s) { problems[s]++; }
	void check(HRESULT hr, const char* what) { if (FAILED(hr)) { char b[128]; snprintf(b, sizeof b, "%s failed (%08lx)", what, hr); problem(b); } }

private:
	struct Object { IDirect3DBaseTexture9* texture = nullptr; IDirect3DSurface9* surface = nullptr; uint32_t blob = 0; bool target = false; };
	std::unordered_map<uint32_t, Object> objects_;
	std::set<uint32_t> unreadable_;
	std::unordered_map<uint32_t, IDirect3DVertexBuffer9*> vbs_;
	std::unordered_map<uint32_t, IDirect3DIndexBuffer9*> ibs_;
	std::unordered_map<uint32_t, IDirect3DVertexShader9*> vs_;
	std::unordered_map<uint32_t, IDirect3DPixelShader9*> ps_;
	std::unordered_map<uint32_t, IDirect3DVertexDeclaration9*> decls_;
	std::unordered_map<uint32_t, std::vector<uint8_t>> small_;      // state blobs, which many draws share
	framecap::Draw last_{};
	bool have_last_ = false, last_forced_ = false;
	std::vector<DWORD> rs_, ss_, ts_;

	const std::vector<uint8_t>& state(uint32_t blob);
	Object& object(uint32_t id);
	void upload(uint32_t id, const std::vector<uint8_t>* data);
	std::vector<uint8_t> shader(uint32_t blob);
	void bind_targets(const uint32_t (&rt)[4], const uint32_t (&rt_sub)[4], uint32_t ds, uint32_t ds_sub);
	void bind_view(const uint32_t (&vp)[4], const float (&range)[2], const int32_t (&scissor)[4]);
};
