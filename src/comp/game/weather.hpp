#pragma once

// The game's weather reported to the runtime's NUMOS sky.
//
// Each frame the sky's current and outgoing TESWeather and the transition
// fraction are read (structs.hpp, Weather) and pushed as
//   rtx.weather.gameWeather          "<form id>, <plugin>:<id>, fnv.<class>"
//   rtx.weather.gameWeatherOutgoing  the same for the outgoing weather
//   rtx.weather.gameWeatherBlend     the engine's transition fraction
// <plugin>:<id> is the form ID without its load index, named by the file that
// holds that index (DeadMoney.esm:0124C2): the same in every load order, so a
// preset shipped for a DLC or mod weather binds it. It needs the NVSE plugin's
// load order; without it only the form ID and the class are pushed.
// The class comes from the record's own data (classification flags, thunder
// frequency, day fog distance, wind) with the thresholds in [Weather], so a
// weather a mod adds is classed like any other. The runtime shows the preset
// bound to the first id it knows: a preset bound to a form ID or a
// plugin-relative ID wins over the class binding.
//
// Outside an engine transition the blend is -1, so a cut (console `fw`, which
// the engine applies with no blend) fades over the preset's transition time.
// For the first frames after a sky appears (a load, a worldspace change) the
// blend is 1 with outgoing = current, so the sky snaps to the weather.
// Without a sky or a current weather (menus, interiors) or when the reads
// fail, the ids are empty and NUMOS shows the dev menu's preset or the
// settings alone.

namespace comp::game::weather
{
	// Writes each class id into the weather.bindings line of the preset
	// [Weather] maps it to, and removes it from every other preset file.
	// Call once at startup, before the runtime reads the preset folder.
	void bind_presets();

	// Once per frame from the sky drive, after the bridge's warm-up.
	void update();

	// The weather last reported, for the session status line: "<form id> <class>",
	// "none", or empty before the first report.
	const std::string& current();
}
