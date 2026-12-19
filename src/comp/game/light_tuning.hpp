#pragma once

#include "shared/fnv_remix_plugin_api.h"

// Light and emissive tuning (docs/light-tuning.md): per-plugin rule files
// that bring placed interior lights and emissive surfaces to vanilla's
// brightness on the path tracer. The rules themselves are light_rules.hpp;
// this is the frame side: reading the files in load order, applying them to
// the light registry in game::update_lights, the emissive factor for the
// API materials, the light dump and the solo filter for captures.
//
// Options: [Lights] Tuning, TuningCellRules, Solo; [RemixApi] EmissiveTuning;
// [Diagnostics] LightDump. All live (Host Settings), all off by default.
// Scope (1.4.0): interior cells, placed lights; effect lights, the Pip-Boy
// light and JIP lights are left as they are.
namespace comp::game::api::material { struct Desc; }

namespace comp::game::light_tuning
{
	// update_lights, after the registry copy and settle(), before the order
	// and the emits: applies gains and offsets to `reg` in place (dimmer and
	// position) and decides what the solo filter keeps.
	void apply(FnvRemixLight* reg, uint32_t n, const FnvRemixFacts& facts);

	// The solo filter keeps light k of the last apply() (the player's light: kind FNVR_LK_PLAYER).
	bool keep(uint32_t k, const FnvRemixLight& l);

	// update_lights, after the emits: `sent[k]` = light k went to a device slot.
	// Writes a requested dump.
	void after_emit(const FnvRemixLight* reg, uint32_t n, const std::vector<uint8_t>& sent, const FnvRemixFacts& facts);

	// The factor the API material's emissive intensity is multiplied by (1:
	// tuning off, outside interiors, no rule). Mixed into the material key, so
	// a change makes new materials. Render thread.
	float emissive_factor(const api::material::Desc& m);

	// The light dump: the next update_lights writes every registry light with
	// its IDs, plugin, cell, values and the rule applied to
	// rtx-remix\logs\lightdumps\<name>.json. Any thread.
	void request_dump(const std::string& name);
	// The dump written since the last request (its path; empty until it is
	// written, or if writing failed) and how many lights it held. Any thread.
	std::string last_dump(uint32_t* lights = nullptr);

	// The solo filter (debug, captures): "off", "base <plugin>:<id>",
	// "ref <plugin>:<id>" (or a run-time form ID in hex), "group keylamp |
	// fillambkick | rest | emissives". Only that light / group is sent; the
	// emissive surfaces only in "emissives" (the light groups switch them off).
	// Takes effect at the next frame. False with `error` set for a bad spec. Any thread.
	bool set_solo(const std::string& spec, std::string& error);

	// Read the files again at the next frame (Host Settings, a toggle).
	void reload();
}
