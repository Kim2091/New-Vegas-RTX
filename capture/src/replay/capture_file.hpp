// Reads a .framecap file (src/framecap/format.hpp). Blobs stay on disk and are read when asked for: a frame of a big
// game does not fit in a 32-bit process.
#pragma once
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>
#include "../framecap/format.hpp"

class CaptureFile
{
public:
	struct Event { uint32_t tag; uint32_t index; };
	std::vector<Event> events;                 // in file order: index into the vector of its kind
	std::map<uint32_t, framecap::Resource> resources;
	std::vector<framecap::Content> contents;
	std::vector<framecap::Draw> draws;
	std::vector<framecap::Clear> clears;
	std::vector<framecap::Stretch> stretches;
	std::vector<framecap::ColorFill> fills;
	std::vector<framecap::Present> presents;
	std::string info;

	explicit CaptureFile(const char* path)
	{
		f_ = fopen(path, "rb");
		if (!f_) throw std::runtime_error(std::string("cannot open ") + path);
		char magic[8];
		uint32_t head[2];
		get(magic, 8);
		get(head, 8);
		if (std::memcmp(magic, framecap::kMagic, 8) != 0) throw std::runtime_error("not a frame recording");
		std::string schema(head[1] < 65536 ? head[1] : 0, 0);
		get(schema.data(), schema.size());
		if (head[0] != framecap::kVersion || schema != framecap::schema())
			throw std::runtime_error("this recording was made by another version of the recorder (its record layout differs)");
		bool end = false;
		uint32_t h[2], chunks = 0;
		while (!end && fread(h, 4, 2, f_) == 2)
		{
			const int64_t next = _ftelli64(f_) + h[1];
			switch (h[0])
			{
			case framecap::TagBlob:
			{
				uint32_t b[2];
				get(b, 8);
				if (b[0] != blobs_.size() + 1) throw std::runtime_error("blob out of order");
				blobs_.push_back({ _ftelli64(f_), h[1] - 8 });
				break;
			}
			case framecap::TagInfo: info.resize(h[1]); get(info.data(), h[1]); break;
			case framecap::TagResource: { framecap::Resource r; rec(r, h[1]); resources[r.id[0]] = r; break; }
			case framecap::TagContent: push(h[0], contents, h[1]); break;
			case framecap::TagDraw: push(h[0], draws, h[1]); break;
			case framecap::TagClear: push(h[0], clears, h[1]); break;
			case framecap::TagStretch: push(h[0], stretches, h[1]); break;
			case framecap::TagColorFill: push(h[0], fills, h[1]); break;
			case framecap::TagPresent: push(h[0], presents, h[1]); break;
			case framecap::TagEnd:
			{
				framecap::End e;
				rec(e, h[1]);
				if (e.chunks[0] != chunks || e.blobs[0] != blobs_.size() || e.draws[0] != draws.size())
					throw std::runtime_error("the recording's counts do not add up: the file is damaged");
				end = true;
				break;
			}
			default: break;
			}
			++chunks;
			_fseeki64(f_, next, SEEK_SET);
		}
		if (!end) throw std::runtime_error("the recording has no end: it was cut short");
	}
	~CaptureFile() { if (f_) fclose(f_); }

	uint32_t blob_count() const { return static_cast<uint32_t>(blobs_.size()); }
	std::vector<uint8_t> blob(uint32_t id)
	{
		if (id == 0 || id > blobs_.size()) throw std::runtime_error("a record names a blob the file does not have");
		std::vector<uint8_t> d(blobs_[id - 1].size);
		_fseeki64(f_, blobs_[id - 1].offset, SEEK_SET);
		get(d.data(), d.size());
		return d;
	}

private:
	struct Place { int64_t offset; uint32_t size; };
	FILE* f_ = nullptr;
	std::vector<Place> blobs_;

	void get(void* p, size_t n) { if (n && fread(p, 1, n, f_) != n) throw std::runtime_error("the recording was cut short"); }
	template <typename T> void rec(T& r, uint32_t n)
	{
		if (n != sizeof(T)) throw std::runtime_error("a record has the wrong size");
		get(&r, n);
	}
	template <typename T> void push(uint32_t tag, std::vector<T>& v, uint32_t n)
	{
		T r;
		rec(r, n);
		events.push_back({ tag, static_cast<uint32_t>(v.size()) });
		v.push_back(r);
	}
};
