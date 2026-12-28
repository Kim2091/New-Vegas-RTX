// Frame recorder: writes whole frames, with everything every draw used, to one .framecap file (format.hpp).
// See docs/frame-tools.md.
#pragma once
#include <cstdio>
#include <string>

struct IDirect3DDevice9;
struct IDirect3DDevice9Ex;

namespace framecap
{
	// Hooks the device. Call it before any other code hooks the same device: the recorder then sees the calls after
	// the other hooks changed them, which is what the next d3d9.dll receives.
	// path_base: folder and name the files start with; a file path_base + "_record.trigger" starts a recording, its text
	// being the number of frames. With keys, F11 records one frame. chain names what runs behind this DLL, for the
	// file's info. ex is the same device when it is a Direct3D 9Ex one, else null.
	void install(IDirect3DDevice9* dev, IDirect3DDevice9Ex* ex, unsigned long create_flags, const std::wstring& path_base,
		const char* chain, FILE* log, bool keys);
}
