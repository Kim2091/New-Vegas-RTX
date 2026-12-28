#include <windows.h>
#include <d3d9.h>
#include "format.hpp"

namespace framecap
{
	bool surface_layout(uint32_t format, uint32_t width, uint32_t height, uint32_t& row_bytes, uint32_t& rows)
	{
		uint32_t bytes = 0, block = 1;
		switch (format)
		{
		case MAKEFOURCC('D', 'X', 'T', '1'): case MAKEFOURCC('A', 'T', 'I', '1'): bytes = 8; block = 4; break;
		case MAKEFOURCC('D', 'X', 'T', '2'): case MAKEFOURCC('D', 'X', 'T', '3'): case MAKEFOURCC('D', 'X', 'T', '4'):
		case MAKEFOURCC('D', 'X', 'T', '5'): case MAKEFOURCC('A', 'T', 'I', '2'): bytes = 16; block = 4; break;
		case D3DFMT_A8: case D3DFMT_L8: case D3DFMT_P8: case D3DFMT_A4L4: case D3DFMT_R3G3B2: bytes = 1; break;
		case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: case D3DFMT_A4R4G4B4: case D3DFMT_X4R4G4B4:
		case D3DFMT_A8R3G3B2: case D3DFMT_A8L8: case D3DFMT_V8U8: case D3DFMT_L6V5U5: case D3DFMT_L16: case D3DFMT_R16F:
		case D3DFMT_CxV8U8: case D3DFMT_A8P8: case D3DFMT_YUY2: case D3DFMT_UYVY: bytes = 2; break;
		case D3DFMT_R8G8B8: bytes = 3; break;
		case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A8B8G8R8: case D3DFMT_X8B8G8R8: case D3DFMT_A2B10G10R10:
		case D3DFMT_A2R10G10B10: case D3DFMT_G16R16: case D3DFMT_X8L8V8U8: case D3DFMT_Q8W8V8U8: case D3DFMT_V16U16:
		case D3DFMT_A2W10V10U10: case D3DFMT_G16R16F: case D3DFMT_R32F: bytes = 4; break;
		case D3DFMT_A16B16G16R16: case D3DFMT_Q16W16V16U16: case D3DFMT_A16B16G16R16F: case D3DFMT_G32R32F: bytes = 8; break;
		case D3DFMT_A32B32G32R32F: bytes = 16; break;
		default: return false;
		}
		row_bytes = (width + block - 1) / block * bytes;
		rows = (height + block - 1) / block;
		return true;
	}
}
