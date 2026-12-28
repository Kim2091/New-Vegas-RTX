// Fallout: New Vegas corrections: the only part of this DLL that changes what the game sends, and only when the
// running exe is the one fnv_addresses.hpp describes. See docs/how-it-works.md, "Camera position".
#pragma once
#include <windows.h>
#include <d3d9.h>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace fnv
{
	// Checks the exe and reads FNV_PROXY_CAMERA. Call once, after the log is open.
	void init(FILE* log);

	// For SetTransform. Returns the matrix to pass on: `m` itself, or `storage` holding the corrected one.
	// `caller` is the return address of the game's call.
	const D3DMATRIX* on_set_transform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* m, const void* caller,
		D3DMATRIX* storage);

	// True when the running exe is the one fnv_addresses.hpp describes (set by init).
	bool known_exe();

	// Once, from the Direct3DCreate9 exports, before the call goes on: the game's own shadow, reflection, HDR and
	// similar settings set in memory as New Vegas RTX 1.4.0 does, with the player's INI files kept (fnv_settings.cpp).
	void apply_game_settings(FILE* log);

	// At the end of the first frame: the HDR setting gets the player's value back. The engine reads it only while it makes the
	// renderer (Renderer_Init), so HDR stays off, and mods that ask for the setting, such as B42 Optics, see it as the player
	// set it.
	void give_back_hdr_setting();

	// How far distant terrain sinks under the loaded cells (fLODLandDropAmount, FNV_PROXY_LOD_DROP overrides it).
	float lod_drop();
	// The picture's size asked for with FNV_PROXY_SIZE. False without one.
	bool picture_size(int& width, int& height);

	// Once, next to apply_game_settings: the engine's low detail pass over the loaded ground is not queued. It draws the
	// same mesh again with the distant land textures and an alpha that is 0 near the player; the path tracer gets a
	// second surface at the same place. FNV_PROXY_GROUND_FADE=1 keeps the pass.
	void leave_out_ground_fade(FILE* log);

	// Once, next to apply_game_settings: distant water takes the engine's near water passes, which read the scene copy
	// and the ripple map, so Remix sees one kind of water. Its own passes shade it from constants alone, which leaves a
	// path tracer without any material. FNV_PROXY_FAR_WATER=1 keeps the distant passes.
	void draw_far_water_as_near(FILE* log);

	// Once, next to apply_game_settings: all water refracts, also where its form has the refraction flag off. Remix knows
	// water by its bent copy of the scene, and the passes without refraction read none. FNV_PROXY_WATER_FLAG=1 keeps the
	// form's own flag.
	void refract_all_water(FILE* log);

	// Once, next to apply_game_settings: distant water gets a ripple map from the engine's own routine, like the water of
	// the loaded cells. Without one it is a flat mirror that starts at a straight line where the ripples of the near water
	// end. FNV_PROXY_FAR_CALM=1 keeps it flat.
	void ripple_far_water(FILE* log);

	// Once, next to apply_game_settings: the engine does not test how much of the sun can be seen, and takes it as hidden,
	// so it draws no glare. Only the glare depends on the test, and the ray traced sky has a sun of its own, while the test
	// makes Remix draw the depth of the whole scene every frame. FNV_PROXY_SUN_CHECK=1 keeps both.
	void leave_out_sun_check(FILE* log);

	// Once, next to apply_game_settings: GetTickCount moves in steps of one millisecond for the game (fnv_clock.cpp). With the
	// system's steps of 15.6 a frame shorter than that can look as if no time passed, and the engine then sleeps. A clock that
	// another mod put there stays. FNV_PROXY_CLOCK=0 leaves the game the system's.
	void use_fine_clock(FILE* log);

	// At the end of a frame: the sun and the moon of the ray traced sky stand where the game's do (fnv_sky.cpp).
	// follow_sky opens the Remix API of the bridge client `bridge` once, after the game has made its device.
	// FNV_PROXY_OWN_SKY=1 leaves the sky to rtx.conf.
	void follow_sky(FILE* log, HMODULE bridge);
	void send_sky();

	// The strength of a glow is a multiplier of up to 30 beside its colour, meant for the engine's HDR picture with its bloom.
	// This is the most that the path tracer gets for a glow that the game adds to the light on a surface. At night and in rooms
	// more would only bleach a lamp to white. By day the game's sum with the sunlight is cut off at 1.
	float strongest_glow();

	// The game's weather for the path tracer's sky (fnv_weather.cpp), called by send_sky. `day` is 1 by day and 0 at night.
	// The brightness of a weather only counts outdoors, so not in a `room`.
	// FNV_PROXY_WEATHER=0 leaves it out.
	void send_weather(FILE* log, uintptr_t sky, bool new_sky, float day, bool room);
	// The stops that the moon's light and, the other way round, its disc get on top of the player's own settings. They go out
	// with the next send_weather.
	void set_moonlight(float stops);
	// How much darker than under a clear sky the light outdoors is with the weather of the last send_weather, in stops and
	// roughly. 24 when the weather is not known.
	float light_lost_to_weather();
	// Sets an option of the runtime. False when the Remix API is not there or refuses it.
	bool set_option(const char* name, const char* value);
	// Sets a value that the runtime reads from the game, such as __sky.settings. False when the bridge cannot send it.
	bool set_game_value(const char* name, const char* value);
	// Reads such a value, also one that the runtime sets. Waits for the runtime, so not in every frame. False when nobody has
	// set it, or it is too long.
	bool read_game_value(const char* name, char* value, unsigned size);
	// A value that the runtime sets and that changes only in its menu. read, once per frame, asks until there is an answer,
	// about once in 20 frames while the menu is open, and shortly after it. True when it got one.
	struct MenuValue
	{
		const char* name;
		unsigned frame = 0, next = 0, last_menu = 0;
		bool known = false;
		bool read(char* value, unsigned size);
	};
	// Whether the runtime's menu is open. Costs nothing.
	bool runtime_menu_open();

	// The game's lamps for the path tracer (fnv_lights.cpp). take_lights when the game has made or reset its device,
	// send_lights at the end of every frame. FNV_PROXY_LIGHTS=0 leaves them out.
	void take_lights(FILE* log, IDirect3DDevice9* device);
	void send_lights(IDirect3DDevice9* device);
	// Copies of the still shapes' corners and triangles, which the engine deletes after their upload (fnv_shapes.cpp).
	// keep_shapes once, before the game loads any. kept_shape by the shape's data: no corners when the engine still has them,
	// and in strips 0xFFFF starts the next one.
	bool keep_shapes();
	bool kept_shape(uintptr_t data, std::vector<float>& corners, std::vector<uint16_t>& triangles, bool& strips);
	struct KeptShapes { size_t shapes, bytes, most_bytes; unsigned left_out; };
	KeptShapes kept_shapes();
	// Lamps that hang inside solid things (fnv_shut_in.cpp). find_shut_in_lamps once. light_begins_at for every lamp of a frame:
	// how far out its light has to begin to get out, 0 for a lamp that is free or not looked at yet. look_at_lamps after them,
	// with the player's place, looks at the next ones. FNV_PROXY_SHUT_IN_LAMPS=0 leaves them shut in.
	void find_shut_in_lamps(FILE* log);
	float light_begins_at(uintptr_t lamp, const float (&place)[3], float reach);
	void look_at_lamps(const float (&from)[3]);

	// The whole room for the path tracer (fnv_culling.cpp): objects of the player's room that the game leaves out because
	// the camera does not see them are drawn too. FNV_PROXY_ROOMS=off leaves the room to the game, "count" only counts them,
	// and "every" draws them in every frame, also in very large rooms. set_rooms changes it in the running game and returns
	// false for an unknown word.
	void draw_whole_rooms(FILE* log);
	bool set_rooms(const char* word);
	// The passes in which the engine only adds more lamps or its fog to a shape it has drawn: "leave" leaves them out, "keep"
	// draws them.
	// draw_whole_rooms sets it from FNV_PROXY_LIGHT_PASSES. Returns false for an unknown word.
	bool set_light_passes(const char* word);
	// Hooks the engine's collection of what a frame draws, once. False when that fails.
	bool take_over_collection();

	// Shapes that stand still are drawn only every few frames (fnv_still.cpp), for as long as the runtime keeps them in between.
	// FNV_PROXY_STILL_SHAPES=every draws them in every frame. draw_still_shapes_in_turns once, after draw_whole_rooms.
	// set_still_shapes changes it in the running game ("turns" or "every"), "list" writes the shapes that do not take turns
	// into the log. False for an unknown word.
	// end_still_frame at the end of every frame.
	void draw_still_shapes_in_turns(FILE* log);
	bool set_still_shapes(const char* word);
	void end_still_frame();
	// For the collection: begin_still_shapes before the world's shapes, then rests for each, true when this frame leaves it out.
	void begin_still_shapes(uintptr_t camera);
	bool rests(uintptr_t shape);
	bool still_shapes_take_turns();

	namespace addr { struct Address; }
	// Puts a function into a slot of one of the engine's tables. `next` gets what was there, which another mod may have changed.
	bool replace_slot(const addr::Address& slot, void* ours, void** next);
	// Puts ours into a call of the engine. next: what the call called, which may be another mod's function.
	bool replace_call(const addr::Address& call, void* ours, void** next);

	// The runtime tells the weapon and the arms from the world by their field of view, so it is never the same (fnv_held.cpp).
	// FNV_PROXY_HELD_FOV=game leaves it as it is. tell_held_objects_apart once, next to apply_game_settings.
	void tell_held_objects_apart(FILE* log);

	// Print Screen saves only the renderer's screenshot, not the game's bmp file too (fnv_screenshot.cpp). FNV_PROXY_SCREENSHOT=game
	// keeps both. Once, next to apply_game_settings.
	void leave_screenshots_to_remix(FILE* log);

	// Flat cards that imitate light and fog are not drawn (fnv_cards.cpp): the path tracer makes both itself, as in New Vegas
	// RTX 1.4.0. FNV_PROXY_CARDS=keep draws them all, "light" keeps the fog cards. leave_out_cards once, after
	// draw_whole_rooms. set_cards changes it in the running game and returns false for an unknown word.
	void leave_out_cards(FILE* log);
	bool set_cards(const char* word);
	// For the collection: whether this shape is such a card.
	bool left_out(uintptr_t shape);

	// The glow of lamps, bulbs and signs without a glow map (fnv_glow.cpp): the engine adds it to the even light, and here it
	// also goes to Direct3D's material state, for rtx.worldSpaceCapture.materialGlowIntensity. FNV_PROXY_GLOW=0 leaves it out.
	// hand_over_glow once, next to apply_game_settings. While hands_over_glow is true, send_glow before every draw from buffers,
	// with the current vertex shader. forget_sent_glow after the device was reset. forget_drawn_shape at the end of a frame, since
	// the engine can free the shape before the next one.
	void hand_over_glow(FILE* log);
	bool hands_over_glow();
	void send_glow(IDirect3DDevice9* device, const void* vertex_shader);
	void forget_sent_glow();
	void forget_drawn_shape();

	// The game's colour pass over the finished picture (fnv_picture.cpp) gets a shader that leaves white lamps and signs white
	// under its tint. FNV_PROXY_WHITES=0 keeps the game's. keep_whites once, next to apply_game_settings. While keeps_whites is
	// true, colour_pass_with_whites for every pixel shader the game makes: the shader to make instead, or nothing.
	void keep_whites(FILE* log);
	// The game's own colour grading, the look of the place and the weather, is kept or left out as the runtime's menu says
	// (fnv_grading.cpp). FNV_PROXY_GRADING=keep|leave decides it instead. grade_by_menu once, next to keep_whites, and
	// follow_grading_choice at the end of every frame. set_grading changes it in the running game and returns false for an
	// unknown word.
	void grade_by_menu(FILE* log);
	void follow_grading_choice();
	bool set_grading(const char* word);
	bool keeps_whites();

	// The player's settings (fnv_player.cpp): a few of the choices here stand in the runtime's menu and are kept in
	// NewVegasRTX.ini next to the game. offer_player_settings once, when the bridge has its connection, after follow_sky.
	// follow_player_settings at the end of every frame. set_player_setting is the menu's way for test runs, false when there
	// is no such setting, it has that value already or it cannot be used.
	void offer_player_settings(FILE* log, HMODULE bridge);
	void follow_player_settings();
	bool set_player_setting(const char* key, double value);
	// Stops the picture in rooms is brighter than the game's settings make it.
	void set_room_brightness(float stops);
	std::vector<DWORD> colour_pass_with_whites(const DWORD* code);

	// Whether FNV_PROXY_SETTINGS=0 asks for the game as it is, for pictures to compare with. Then the changes of the picture
	// below stay out unless their own variable asks for them.
	bool wants_original();

	// The game shows a saved picture of the world behind the open Pip-Boy. Here it draws the world anew in every frame, so that
	// the Pip-Boy is part of the ray traced scene (fnv_menus.cpp). FNV_PROXY_PIPBOY=saved keeps the saved picture, as the other
	// menus do. keep_world_behind_pipboy once, next to apply_game_settings, ask_for_world_behind_pipboy at the end of a frame.
	void keep_world_behind_pipboy(FILE* log);
	bool set_live_pipboy(bool live);
	void ask_for_world_behind_pipboy(IDirect3DDevice9* device);

	// For automated test runs only, with FNV_PROXY_COMMANDS=1: the game runs the lines of the file `path` as console
	// commands, without its console being open, and the file is deleted. Call on the thread of the game's main loop. A
	// line "status" writes the shown menus and the player's cell to the log instead, and "dump <n>" asks for a dump of the
	// next n frames. Typing into the console depends on the game seeing every key, which it does not when a frame takes long.
	void run_command_file(FILE* log, const wchar_t* path);
	// What the test commands do in every frame. Call at the end of a frame.
	// "livebackground on" asks the game for a new picture behind its menus, as mods that show the live game there do.
	// "livepipboy on|off" does the same for the Pip-Boy alone (set_live_pipboy).
	// "turn <degrees> <n>" turns the player by the same angle in each of the next n frames.
	// "rooms off|count|whole|every" changes what draw_whole_rooms does, "cards leave|light|keep" what leave_out_cards does.
	// "lightpasses leave|keep" is set_light_passes, and "setting <name> <value>" is set_player_setting.
	// "interface|hud|god|ai|collision|freeze on|off" set a state that the console can only flip, and "status" writes it down.
	// "stayactive on" lets the game run on without its pause menu while another window has the keyboard.
	void run_frame_commands();

	// The report that a player sends when something went wrong (fnv_report.cpp, docs/problem-report.md). start_report once, from the
	// Direct3DCreate9 exports: starts NewVegasRTX-Reporter.exe if it lies in `folder`, beside this DLL. FNV_PROXY_REPORTER=0 leaves it
	// out, and so do automated runs (FNV_PROXY_COMMANDS=1) without FNV_PROXY_REPORTER=1. update_report at the end of every frame:
	// counts it, and writes the player's place down every five seconds.
	void start_report(FILE* log, const std::wstring& folder, const std::wstring& game_folder);
	void update_report();

	// For a dumped draw: the vertex shader's hash (FNV-1a of its bytecode, as tools/fnv/shader_hashes.py prints it),
	// registers c0-c7, and the view and projection last passed on, so a placement failure can be worked out offline.
	void dump_draw(FILE* log, uint64_t vs_hash, const float (*c)[4]);

	// Appends the camera line to the periodic report.
	void report(FILE* log, unsigned frames);
}

// Writes the next `frames` frames draw by draw to the trace.
void dump_frames(unsigned frames);

namespace crashlog
{
	// Writes the first few fatal exceptions of the process to the log: code, module and offset, registers, and the
	// return addresses on the stack. Changes nothing: the exception goes on to the game's own handlers.
	void install(FILE* log);
}
