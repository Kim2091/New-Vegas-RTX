# How the capture proxy works

This is the engine side of New Vegas RTX 2.0. Instead of the 1.x way (a d3d9 wrapper and an
xNVSE plugin feeding the Remix API), the game's own D3D9 draws go to the Remix runtime from the `dev` line, and its
World Space Capture replays each vertex shader draw with the camera matrices set to identity, so the game's own
shader writes world positions. FNV's shaders keep their constant tables (`Data/Shaders/*.sdp`), which World Space
Capture needs to find the camera constants by name. How it works: `documentation/WorldSpaceShaderCapture.md` and
`documentation/WorldSpaceShaderCaptureGuide.md` in [Remix Plus](https://github.com/RemixPlus/remix-plus).

## What runs

- `d3d9.dll` in the game folder is the render trace (`src/trace`). It loads `d3d9_remix.dll` from its own folder
  (the Remix bridge client) by its full path, and the system `d3d9.dll` only when that file is missing. It changes
  no draw. It changes only the view and world transforms the engine's camera routine sets (see "Camera position").
  Its report is `FalloutNV_trace.log` next to `FalloutNV.exe`.
- `d3d9_remix.dll` and `.trex/` are the bridge client, bridge server and runtime. The runtime needs
  `rtx.worldSpaceCapture.fixedFunctionCamera`.
- `rtx.conf` started as New Vegas RTX's `rtx.conf`, without its texture lists, plus these lines:

  ```
  rtx.worldSpaceCapture.enable = True
  rtx.worldSpaceCapture.autoDetect = False
  rtx.worldSpaceCapture.fixedFunctionCamera = True
  rtx.worldSpaceCapture.relativeClipMatrices = True
  ```

  No shader constant is named. The camera comes from the view and projection the engine sets through
  `SetTransform` (with the position the trace puts back), and every matrix in a vertex shader that reaches the
  position is tested by value: one that is that camera times an object transform places the draw
  ("Camera-relative clip matrices" in the runtime's `documentation/WorldSpaceShaderCapture.md`). Vanilla
  `ModelViewProj` passes as object times camera, `SkinModelViewProj` as the camera times the camera's position (the
  bones are in world space relative to the camera). The engine uploads its matrices by register, so a shader mod can
  name them anything; placement by value does not depend on that.

  Don't start from New Vegas RTX's texture lists (`rtx.ignoreTextures`, `rtx.terrainTextures` and the like). They were
  made for its own way of drawing: they take the water away and leave the ground brown and flat here, and textures from
  mods are never on them. The materials come from the game's shaders instead, with these options of the capture:

  | Option (`rtx.worldSpaceCapture.`) | What it gives |
  |---|---|
  | `autoDetectMaterials`, `recoverLitMaterials` | colour textures and tints from the pixel shaders |
  | `vertexColorFromShader` | the tint painted into ground, rocks and houses. The game keeps it in COLOR0 of most meshes, as four floats, and hands the ground's on in TEXCOORD1, while COLOR0 holds the ground's layer weights there |
  | `normalMapsFollowShader` | normal maps with their axes the way each shader takes them |
  | `opacityFromShader` | the opacity of dust, smoke and fading objects, a pixel shader constant (`MaterialColor.a`) |
  | `sceneCopyWater`, `waterWithoutWalls` | water |

  Not used, and why:
  - `sharedCameraConstants = ModelViewProj, SkinModelViewProj` works for the game's own shaders, but misses a
    replacement shader whose constant table names the matrix differently.
  - `autoDetect = True` takes the game's own camera constant (`SkinModelViewProj`) as the camera. In this engine
    that matrix has no position (camera-relative rendering), so the world was placed relative to the camera and
    flickered while moving.
- xNVSE still loads; only New Vegas RTX's plugin (`Data/NVSE/Plugins/fnv_remix_nvse.dll`) is set aside.

The bridge client loads the system `d3d9.dll` by its full path and finds `.trex` from its own path, so the wrapper,
which is also named `d3d9.dll`, is not in its way. The wrapper does not use the Remix API, so the helper that looks
up `d3d9.dll` by module name is never called. Exports the bridge client lacks (`PSGPError`, `PSGPSampleTexture`,
`Direct3DShaderValidatorCreate9`) come from the system `d3d9.dll`.

## Camera position

The engine draws relative to the camera. `NiDX9Renderer::SetupCamera` stores the camera's world position in a
global, the engine subtracts it from every world and bone matrix it uploads, and Direct3D gets a view matrix that
only rotates. Without a correction the capture sees a camera that never leaves the origin, and the world shifts
whenever the player walks.

The trace puts the position back (`src/trace/fnv.cpp`):

- A view matrix set from SetupCamera, recognised by the return address of its call, gets the camera position in its
  translation.
- World matrices set while that view is current get the position added, so `world * view` is unchanged for
  fixed-function draws.
- Views set by any other code, and the world matrices under them, pass unchanged.
- The game's memory is only read.

The addresses are in `src/trace/fnv_addresses.hpp`, from the FNV decompilation
(https://github.com/momusdigital/fnv_decomp, CC0), for FalloutNV.exe 1.4.0.525. `FNV_PROXY_CAMERA=0` turns the
correction off.

Other mods (script extender plugins, shader mods) must not switch it off, so:

- The exe is recognised by its link time stamp (the same for GOG, Steam and the patched Epic exe), not by code bytes
  another mod may have hooked. On another exe nothing is changed.
- Any view call from inside SetupCamera counts as the engine's, so a mod's detour in front of the routine does not
  matter.
- If another mod has changed the routine's code, its view calls may come from elsewhere. Then a view that only
  rotates is taken as the engine's: that is the engine's convention, and the camera position is read as before. The
  first line of `FalloutNV_trace.log` says which rule is in use.
- Views from other code are logged with their module and translation (first four).
- Each report lists the camera positions seen in it with counts: the world camera and the others (menus, local map).

The trace also writes the first fatal exceptions of the game process to its report: the module and offset, the
registers, and the return addresses on the stack.

## Game settings

At the game's first `Direct3DCreate9` call the trace sets the game's own graphics settings in memory the way New
Vegas RTX 1.4.0 does (`src/trace/fnv_settings.cpp`, list taken from 1.4.0's `game_ini.cpp` without
`bStaticMenuBackground`):

- Off: shadow maps (`bDrawShadows`, actor and canopy shadows), water reflections, depth and
  displacements, HDR, multisampling.
  After the first frame the HDR setting shows your own value again (`fnv::give_back_hdr_setting`). The engine reads it only
  while it makes the renderer, so HDR stays off, but mods ask for the setting: B42 Optics, for example, opens a message box
  when it is off.
- On: water refractions. The water shader then reads a copy of the scene bent by its ripples, by which Remix knows it
  as water (`rtx.worldSpaceCapture.sceneCopyWater = True`). Without them its only texture is the ripple normal map,
  which showed as a purple surface.
- Kept as you set it: the refraction shader (`bUseRefractionShader`, heat haze and invisibility). 1.4.0 turns it off. The
  Holo Panel Pip-Boy mod draws its panel with it, and without it the panel is black, without its frame and with blurred labels.
- Kept as you set them: depth of field (`bDoDepthOfField`) and radial blur (`iRadialBlurLevel`). 1.4.0 turns them off. The
  game's last passes draw them over the ray traced picture: conversations, the Pip-Boy, V.A.T.S. and explosions use them.
- Set: anisotropy 1, no mip skipping.
- At least: decal distance 1500, `fBlockLoadDistance` 131072, specular distance 200. A larger value of yours or of a mod stays.

Only drawing code of the game reads the settings that change (checked in the program, 2026-12-24), so none of them switches
game logic that a mod may rely on, as the refraction shader's setting did.

These passes are replaced by the path tracer. They also draw the scene from other cameras (the sun, a water
mirror), which the capture would have to tell apart from the player's camera.

The game reads both INI files before that call, so the values are in place before the renderer reads them. The
engine writes its settings back to `Fallout.ini` and `FalloutPrefs.ini` (at a quit, after the settings menu): a
detour on that write puts your own values back around it, so your INI files keep them. If the detour cannot be
placed (another exe), nothing is changed. The trace log lists every changed value (`FNV game settings ...`).
`FNV_PROXY_SETTINGS=0` leaves the game's values alone. `FNV_PROXY_SIZE=3840x2160` sets the size of the game's
picture for one run, also above the screen's, for example for screenshots. The game then runs in a window of that
size, and the size is added to the list of the screen's modes, since the game refuses one that is not there. The addresses are in `src/trace/fnv_addresses.hpp`.

`fLODLandDropAmount` goes from 230 to 1000: distant land sinks that far under the loaded cells. It is a precaution; a
comparison at Cottonwood Cove (2026-12-22) showed no difference. `FNV_PROXY_LOD_DROP=230` puts the game's value back.

## The second ground pass

The engine draws most loaded ground meshes twice: first with the detailed ground textures, then again with the distant
land textures (engine pass 560, `BSSM_LANDLO_A`, shaders `SLS2080.vso` and `SLS2082.pso`), blended in with the
distance and fully transparent near the player. The path tracer gets a second surface at the same place, and the low
detail one covers the detailed ground.

The engine queues that pass only while one byte is set (0x011F94AB). `TES::LeaveInterior` sets it when the player
arrives outdoors in a world with distant land; in other worlds it stays 0 and the engine leaves the pass out. The
trace changes the value that code writes from 1 to 0 (`fnv::leave_out_ground_fade`), after checking the code bytes.
No shader is named, so ground shaders from mods are not affected. `FNV_PROXY_GROUND_FADE=1` keeps the pass. The log
line starts with `FNV ground:`.

## Distant water

The engine draws distant water with passes of its own (575 `BSSM_WATER_LOD` and 576). Their shader `WATER034.pso` reads
no texture and works its colour out from constants, so a path tracer has nothing to tell it by: it became a white sheet
beyond the loaded cells. The water object picks these passes by one byte, "distant water" (+0x61). The trace takes the
two jumps to that choice away (`fnv::draw_far_water_as_near`), after checking the code bytes of both, and the engine then
picks the near water pass by the object's other settings, with the scene copy and the ripple map. No shader is named, so
water shaders from mods are not affected. `FNV_PROXY_FAR_WATER=1` keeps the distant passes. The log line starts with
`FNV water:`.

That alone gives the distant water a near pass without refraction (`WATER007.pso`), which reads no copy of the scene, and
Remix knows water by that copy. The engine turns refraction on per object, when the setting `bUseWaterRefractions` is on
and the water's form (`BGSPlaceableWater`) carries the flag 0x200. The form of the distant water does not, and water from
a mod can lack it too. `fnv::refract_all_water` takes the jump on the flag away, so the setting alone decides.
`FNV_PROXY_WATER_FLAG=1` keeps the flag.

With both changes the distant water is clear water in the game (runs of 2026-12-22), but a perfectly flat one: a mirror
that starts at a straight line where the ripples of the near water end. The sky between two cliffs then shows in it as a
hard-edged white patch that looks like a hole. The engine draws one ripple map per water form and frame and hands it to
the water of the loaded cells only, because the distant water is a group of its own outside that list, so the shader
takes the flat default map. `fnv::ripple_far_water` replaces one call in that routine and runs the engine's own ripple
step (0x004E3D60) for the distant group too. `FNV_PROXY_FAR_CALM=1` keeps the distant water flat. In the run of 2026-12-22
the ripples reach the far shore, and the line and the white patch are gone. From high above, the repeats of the ripple
map show as a regular pattern far away.

The distant water's meshes have walls that hang 11798 units (about 170 m) below their edges. The path tracer shows them as
thin bright lines on flat water, and the runtime option `rtx.worldSpaceCapture.waterWithoutWalls` leaves them out.

## The sun check

Every frame the engine asks the graphics card how much of the sun can be seen: it draws a small shape at the sun inside
an occlusion query (`SKYSUNOCCL.pso`), against the depth of the scene. `Sun::Update` sizes the sun's glare by the
answer, and nothing else in the exe reads it. The ray traced sky has a sun of its own, but because of the check Remix had to
draw the depth of the whole scene as raster every frame (about 1100 draws in Goodsprings). `fnv::leave_out_sun_check`
changes two places, after checking the code bytes of both:

- `Sun::StartSunOcclusion` writes 0 instead of 1 to ask for the check, so it is not drawn.
- `Sun::GetSunOcclusionPercent` answers 1, all of the sun hidden, so the engine hides the glare. Without a check it answers
  0, and the glare is drawn at full size every frame. The glare is a screen-space draw into the scene's image, which Remix
  takes as the start of the interface: the ray traced image then goes in too early, the game's colour pass
  (`ISCinematic.pso`) runs over it, and `captureWithoutPixels` stops working (run 20261222-223548).

V.A.T.S. has occlusion queries of its own, which stay. `FNV_PROXY_SUN_CHECK=1` keeps the check and the glare. The log line
starts with `FNV sun:`.

## Whole rooms

The game draws only what the camera sees. In a path traced room the walls behind the player then do not exist: daylight comes
in, and mirrors and lamps miss half of the room. `src/trace/fnv_culling.cpp` lets the engine draw the rest of the room
too.

The engine collects the shapes of a frame through its culling object (`BSCullingProcess`), in the call of
`BSShaderUtil::AccumulateScene` that draws the world. Two slots of that class's table are taken over:

- **Slot 18, a whole scene.** The engine's own collection runs first and unchanged. If it was the world's and the player is in
  a room, the models of the room's placed objects are then handed to the same culling object, set to take everything (mode 3,
  no planes). The settings are put back afterwards.
- **Slot 19, one shape.** Every shape on its way to the draw list passes here. The ones the engine took are remembered for the
  frame, so none is drawn twice.

Some large parts of a room, such as walls that reach across the portals between two halves of a hall, hang in no scene. The
engine keeps them in a list of its portal graph and draws them after the scene. They are recognised by that list. Without them
the Gomorrah's hall lacked 45 walls, floors and columns behind the player, and the sun shone in.

Left out are objects that a script or the game has hidden, people and creatures, shapes with a skin, see-through shapes, and
every class other than plain triangles, such as smoke. Nothing is done outdoors, while another thread is changing the room's
list, or with the engine's two-thread drawing (`bMTRendering`). A mod's function in the same table is called in place of
the engine's.

A very large room, such as the ground floor of Gomorrah with 2,150 shapes out of sight, would keep the engine busy for longer
than the frame may take. With more than 500 objects out of sight they therefore take turns: each is drawn in two frames in a row
out of 14. The runtime keeps it in between, since the proxy turns `rtx.antiCulling.object.enable` on for as long as such a room
lasts. Three rules keep that right:

- An object in the view, or near its edge, is drawn in every frame. The runtime drops a kept object that is in view and was not
  drawn, because the game removed it. The cone is 1.2 times as wide as the camera's view.
- Two frames in a row, because the runtime keeps only what it has seen in two.
- An object whose shapes moved between two frames is drawn in every frame for the next 300, so a fan or a door behind the
  player does not flicker in a mirror.

A room without a single lamp, such as the Great Khan cave, is left as the game draws it. The game lights it evenly from nowhere,
which the path tracer has no source for, so closed off from the sky it would be black. Daylight then still comes in through the
missing walls, as in New Vegas RTX 1.4.0. The test mode `every` draws such rooms whole too.

`FNV_PROXY_ROOMS=whole` is the default, `every` does the same without turns, `count` only counts, and `off` leaves the room to
the game, as `FNV_PROXY_SETTINGS=0` does. In
automated runs the test command `rooms off|count|whole|every` changes it in the running game. The log lines start with `FNV rooms:` and give, for each room, the
shapes the game took, the ones it left out, the objects that waited for their turn, and the time the second step takes.

When something is missing out of view, `rooms remember` before a look around and `rooms missing` after it name every shape that
the game has drawn in between and that is not drawn now, with its class, blend flags, place, size, and the nodes above it.

## Passes for lamps and fog alone

The game lights a surface with only a few lamps at once. For the others it draws the shape again and adds their light, and for
their highlights once more. The path tracer lights the surface itself, so the runtime prepared every one of these passes only to
drop it. In a large room with 68 lamps they were a quarter of all draws.

Every render pass enters the draw list through slot 35 of the batch renderer's table (`kAddPass` in `src/trace/fnv_addresses.hpp`).
While the shapes of the world are collected, passes with the engine's numbers for more lamps (`BSSM_DIFFUSEPT2*`,
`BSSM_DIFFUSEPT3*`) and for highlights (`BSSM_2x_SPECULAR*`) stay out of it, unless the pass is the shape's first. The numbers belong
to the engine, so shaders of mods do not matter. All other passes, such as those with the texture, stay.

The same goes for the passes that lay the game's fog over a shape drawn in several passes (`BSSM_FOG*`). The runtime has a fog of its
own and leaves the game's out. In a casino hall they were 104 of 915 draws. With ray tracing switched off for a look at the game's own
picture, such shapes are therefore without fog.

`FNV_PROXY_LIGHT_PASSES=leave` is the default, `keep` draws them, as `FNV_PROXY_SETTINGS=0` does. In automated runs the test command
`lightpasses leave|keep` changes it in the running game. The `FNV rooms:` log lines give the passes of a frame, kept and left out.

## Still shapes

A path tracer keeps the scene, so a wall that has not moved does not have to be drawn in every frame. `src/trace/fnv_still.cpp`
has such shapes take turns: a shape that has stood still for 10 frames is drawn in one frame of up to 8, and the runtime keeps it
in between (`rtx.antiCulling.object.framesToKeepStillObjects`, which the proxy sets to 10). This saves the work of the game, the
bridge and the runtime for all of the shape's passes. It works in rooms and outdoors, for what the camera sees and for what
"Whole rooms" adds. Rooms then need no turns of their own.

The check sits in slot 19 of the engine's culling object (see "Whole rooms"). Each shape's place and properties are compared with
those of the last frame, and any change draws it at once and starts the count anew. Only solid shapes with the engine's lit or
unlit shader take turns. In every frame are drawn:

- people, creatures and everything else with a skin, and shapes with an animation on themselves or on a property,
- what people and creatures wear or hold, such as hair, hats, weapons and the Pip-Boy, also while they stand still. The runtime
  only knows such a part again when its owner starts to walk if it was drawn in the frame before. Otherwise a second copy hung in
  the air for a moment,
- see-through shapes, decals, refracting shapes, hair, water, trees, grass, the ground and the distant land. Unlit shapes that fade
  when seen from the side, such as the crowns of the aspens in Jacobstown, are see-through to the engine also when their model does
  not say so,
- shapes that fade in or out, as things do that come into view, until 10 frames after the fade. The runtime takes each step of a
  fade for another object, and does not keep an object that it saw once or that is see-through,
- all shapes for 10 frames after the camera jumped by 100 units or more in a frame, and after a menu or a loading screen,
- all shapes while the game blurs the distance and for 30 frames after, because the blur reads the depth of what was drawn,
- all shapes while the runtime does not keep them, for example when ray tracing is switched off in its menu. The proxy reads the
  game value `__world.framesToKeepStillObjects` for this, at the start and while the menu is open.

At least about 100 still shapes are drawn in each frame, because the runtime finds the camera by the draws of the scene. A place
with few shapes therefore has shorter turns, and one with fewer than 200 has none.

An object that is taken away stays in the picture for up to 10 frames.

When the runtime has to compile another shader in the middle of play, it shows the game's own picture until that is done, mostly
about a second. The proxy does not learn of it, since each question makes the game wait for the runtime, so still shapes can blink
in that second.

`FNV_PROXY_STILL_SHAPES=turns` is the default, `every` draws all of them in every frame, as `FNV_PROXY_SETTINGS=0` does. In
automated runs the test command `still turns|every` changes it in the running game. The log lines start with `FNV still shapes:`
and give the shapes of a frame, those that stand still and those left out. `still list` writes the shapes that
are drawn in every frame into the log, by reason and with the names of the nodes above them.

## Screenshots

Remix Plus saves a PNG to the `Screenshots` folder when Print Screen is pressed. The game has a function of its own on the same key,
which writes `ScreenShot<n>.bmp` next to the game. `src/trace/fnv_screenshot.cpp` takes that call out, as 1.4.0 did, so one press
gives one picture. A mod that has put its own function there keeps it. `FNV_PROXY_SCREENSHOT=game` keeps both. The log line starts
with `FNV screenshots:`.

Mods can still read the finished picture from the back buffer: `client.enableBackbufferCapture` is on in `.trex/bridge.conf`.

## The weapon in the player's hands

The game draws the weapon, the arms and the Pip-Boy with a field of view of their own, 55 degrees against 75 for the world. The
runtime knows held objects by that difference. It keeps them out of walls, lights them for themselves, and never keeps them
from one frame to the next as it does with a wall that stands still.

A setting, a mod or the console command `fov` can make the two equal. The weapon then counted as part of the world: when the
player started to walk or turned, a second weapon stayed behind for up to 10 frames. So `src/trace/fnv_held.cpp` replaces the
engine's function that returns the weapon's field of view for drawing. When it is within 0.25 degrees of the world's, it returns
the world's plus 0.25, which nobody can see. The player's own values do not change, so mods read what they have set.
`FNV_PROXY_HELD_FOV=game` leaves it as it is, and so does another mod that has changed the same function. The log line starts
with `FNV held objects:`.

## Light and fog cards

The game's renderer has no light in the air and no glow around a lamp, so its models carry flat cards that imitate both: light
beams from windows, glows and flares, and fog that drifts. The path tracer makes them itself (`rtx.volumetrics`), and a card
on top is a second light that belongs to no lamp. New Vegas RTX has left them out since 1.2.0, and `src/trace/fnv_cards.cpp`
does the same. It goes by what the engine knows about a shape and never by a model or texture name, so the cards of mods are
covered and new textures change nothing:

| Card | Rule |
| --- | --- |
| Light: beam, glow, flare | unlit shader, adds to the picture, faces the camera or follows the light outdoors, part of a static object or a static collection, or of an activator when it follows the light outdoors and fades when seen from the side |
| Fog, mist, haze | unlit shader, covers by its alpha, a controller moves its texture, fades when seen from the side, part of a placed object |
| The shell of the Pip-Boy's light | adds to the picture and has the name by which the engine finds it, `PipboyLightEffect` |

The beams under the street lamps of the Strip and Freeside are activators, since a script switches them with the hour. Among the activators
of the game only beams and glows have both flags; neon, lasers, screens and force fields lack one (`re/glow_cards_by_form.py` lists them).

Particles such as fire, smoke and sparks stay, and so do neon signs and holograms that are not static objects, people,
weapons, and glow maps. Of the game's own models with a moving texture, nearly all fog, smoke and beams fade when seen from
the side; running bulbs and neon, water jets, screens, lasers and the walls of poison cloud do not, and stay. The check sits in slot 19 of the engine's culling object (see "Whole rooms"), so such a card is never
drawn and costs nothing.

`FNV_PROXY_CARDS=keep` draws them all, `light` leaves out the light cards only. In automated runs the test command
`cards leave|light|keep` changes it in the running game. The log lines start with `FNV cards:` and name each form once.

## Lamps and signs that glow

A light bulb, a wall lamp or a neon sign without a glow map has a glow colour in its material. The engine adds that colour to the
even light of the room before it hands the sum to the shader, so the runtime saw an ordinary dull surface.
`src/trace/fnv_glow.cpp` reads the colour where the engine adds it (`kAddGlowCall`) and puts it into Direct3D's material state
right before the draw, for `rtx.worldSpaceCapture.materialGlowIntensity`. The colour is the engine's own, so lights that change,
windows that follow the light outdoors and the models of mods are covered. The strength beside the colour goes up to 10 in the
game's models, for its HDR picture with bloom. At night and in rooms it is taken up to 2, since more only bleaches a lamp to white.
By day the limit is 1. The game adds a glow to the light on a surface and cuts the sum off at full brightness, so by day the brightest
glow looks like a white wall in the sun. The path tracer's sunlit wall is much brighter than a lamp of the night, so glowing surfaces do
not follow the lamps down to their strength by day (see "The brightness of rooms" for `rtx.hostCalibration.emissiveOffsetEv`). Without that the
crystals of Big MT and the window panes of Cottonwood Cove were dark at noon.

A glow belongs to the pass that the engine set up with it (`kDrawnPass`), and no other draw takes it over. The engine draws its simplest
lit shapes, such as the walls of houses, with the same vertex shader but sets them up without handing over a glow. By the shader
alone, such a wall would take the glow of the lamp drawn before it, which with still shapes drawn in turns is a whole house.

A shape with a glow map keeps the way of the shader, which multiplies the map by the glow colour and cuts the sum of all light off at full
brightness. The engine multiplies the strength into that colour only while it draws its HDR picture, which the proxy turns off. The proxy
does it after the engine's own routine (`kGlowMapCall`), up to 2 in all, so a strong glow shows all of its texture, as in the game.
Big MT's crystals are such shapes (strength 8). With `FNV_PROXY_COMMANDS=1` the log names each kind of glow the engine hands over, once.

Neon tubes, running lights and other unlit shapes have such a strength too, up to 30. The engine multiplies it in only while it draws its
HDR picture, which the proxy turns off, so they reached the shader like painted signs and
`rtx.worldSpaceCapture.unlitBrightLayers` found nothing above 1. The proxy multiplies it in after the engine's own routine
(`kUnlitColourCall`), up to 2, so tubes that follow the light outdoors come on early in the evening.

In the same place the proxy keeps the even light at 1/16 or more, and it gives the shaders of the ground and of lit objects clear air
instead of the engine's fog. The runtime finds the paint of the ground by the light on it, and neither darkness nor thick fog leaves any of
it to see. The dust storm of Hidden Valley has both at noon: no light, and fog with a power of 0, which the shader turns into full black
fog. The ground turned black there and stayed black in the next weather. The haze of the ray traced picture comes from the weather itself.

`FNV_PROXY_GLOW=0` leaves the glow out. With `FNV_PROXY_SETTINGS=0`, for pictures of the game as it is, glow, light, fog, the cards of light
and the picture behind the Pip-Boy all stay the engine's. The log lines start with `FNV glow:`.

## White stays white

The last pass of the game's picture is `ISCinematic`: it takes colour out, adds the weather's tint, and applies contrast, brightness
and fades. In the engine's HDR picture (`ISHDRBLENDINSHADERCIN`) the same rules run while a lamp is still many times brighter than
white, so the result is cut off at white whatever the tint. The ray traced picture arrives finished, with white as its brightest
colour, and the tint of the night turned white into (165, 185, 255): every lamp and sign was blue and a third darker.

`src/trace/fnv_picture.cpp` gives that pass a shader with the same rules and a way through for the brightest colours. From 0.6 of white
on a colour goes over to itself without tint and contrast. Fades still cover it, a brightness below one half still darkens it, a picture
without colour stays without colour, and nothing gets darker than before. The game's shader is recognised by all of its instructions, the
same in every shader package of the game, so a mod's own version of it stays. `FNV_PROXY_WHITES=0` keeps the game's shader, and so does
`FNV_PROXY_SETTINGS=0`. The log lines start with `FNV picture:`.

## Colour grading

The game colours its picture by place and weather: less colour, a yellow or blue tint, more contrast. The runtime's menu has a switch
for it, **Game's Color Grading** (`rtx.tonemap.gameColorGrading`), and `src/trace/fnv_grading.cpp` carries it out.

`Main::OnIdle_UpdateImageSpace` puts the look of every frame together from three parts: the look of the place, the changes of the weather,
and the changes of effects, such as an injury, a drug, V.A.T.S. or a fade to black. Two of its calls are taken over. With the switch off,
saturation, contrast and brightness of the first two parts become 1 and their tint 0. Effects then work on a neutral picture and stay
visible. Blur, depth of field, fades and the picture behind menus do not change. The colours are left out before any shader reads them, so
this also works with a mod's own colour shader, and for the look that a weather mod brings.

The proxy tells the runtime with the game value `__grade.canLeaveOut` that it can do this, and reads the choice from
`__grade.leaveOut`, at the start and while the menu is open. `FNV_PROXY_GRADING=keep` or `leave` decides it instead. With `FNV_PROXY_SETTINGS=0`
the colours stay. In automated runs the test command `grading keep|leave` changes it in the running game. The log lines start with
`FNV grading:`.

## The clock

The engine measures each frame with `GetTickCount`, which moves in steps of 15.6 ms. `BSTimer::Update` (0x00AA4EE0) makes
every frame at least 10 ms long: when less than that seems to have passed, it sleeps for the rest. With frames shorter than
15.6 ms the clock does not move in some of them, the engine takes that for no time at all and calls `Sleep(9)`, and because
`Sleep` follows the same coarse timer that lasts up to two steps. At 13.5 ms per frame this hits about every 7th frame. The
engine's main loop and the interface's worker each do it, and the main loop then also waits for the worker. In the saloon of
Goodsprings such frames took 23 to 25 ms instead of 13.5 (run 20261223-071626), whatever the renderer did.

`fnv::use_fine_clock` points the exe's import of `GetTickCount` to a function that counts single milliseconds with the
performance counter, starting from the system's value, and asks Windows for a timer step of 1 ms. The engine's limit of 100
frames per second stays. Mods such as New Vegas Tick Fix replace the same import. When one was there first, its clock stays.
`FNV_PROXY_CLOCK=0` leaves the game the system's clock. The log line starts with `FNV clock:`.

## The Pip-Boy

When the Pip-Boy opens, the game draws the world once into a texture and shows that picture behind the Pip-Boy until it closes. Without a
world in the frame there is nothing to ray trace, and the arm, the housing and the screen would come from the game's own drawing.

`fnv::keep_world_behind_pipboy` therefore keeps the byte set that asks for that picture (0x011D890A) while the Pip-Boy's state
(`InterfaceManager` + 0x4BC) is anything but closed and the game is in menu mode (0x00702360), so the engine draws the world in every
frame. The second condition matters: while the arm is being raised, or when a mod or `closeallmenus` closes the menu and leaves the state
behind, the engine draws the world itself. It would then draw it twice, and the second drawing goes over the ray traced picture.
The other menus keep the saved picture, and `FNV_PROXY_PIPBOY=saved` keeps it behind the Pip-Boy too. The runtime needs
`rtx.worldSpaceCapture.objectsOverLivePicture`.

The engine holds the interface's lock while it draws the picture, and its call at 0x008719F8 that draws the Pip-Boy's screen waits for the
interface's update, which needs that lock: the game stops for good. The call therefore goes to a function that leaves the screen out while
its own thread holds the lock. The engine draws the screen again right after the picture. When another mod changed that call before, its
target is called instead of the engine's. The log line starts with `FNV Pip-Boy:`.

The texture with the Pip-Boy's screen comes from the engine's pool of textures and goes back there after each frame, and so does the picture
behind the menus. While the arm is being raised, nothing draws into the screen's texture yet, so the screen showed the world of the frame
before. `blank_empty_screen` makes it black in the frames in which 0x00871A50 leaves it alone, as it is in the game.

## The sun and the moon

The ray traced sky has a sun and a moon of its own. Without help they stay where `rtx.conf` puts them, so 23:00 looks like
day. `fnv_sky.cpp` reads the game's sky at the end of every frame and sends the two directions and the moon's phase through
the Remix API of the bridge client (`rtx.atmosphere.sunElevation`, `sunRotation`, `moon0.*`). Nothing about the path is
fixed here: the time of day, the climate's sunrise and sunset and mods that change them decide.

- The direction is the way from the sky's middle to the sun's root node, or to the moon's disc, in world axes.
- The engine moves its sun over the same arc at night and hides the disc, so at midnight it stands at the top of the sky.
  Between sunset and sunrise (the hours of `Sun::Update`, 0x00641830) the arc is taken below the horizon.
- The moon shows a new phase only after it was below the horizon, as in the game.
- The moon gives the same light at every phase (`moonlightGainStops+=` in `__sky.settings`, so the player's own Moonlight Brightness still counts), and only its disc shows the phase. The
  game's nights are equally bright all month, while a real new moon would leave them black. The new moon is
  shown as a thin crescent, since the runtime brightens a night by 16 stops at most.
- A sky that was just loaded is read after 30 good frames. Indoors the last directions stay.
- A value is sent only when it changes. The runtime keeps its readings of unchanged draws when only such a setting changes.

It needs `exposeRemixApi = True` in `.trex/bridge.conf`. `FNV_PROXY_OWN_SKY=1` leaves the sky to `rtx.conf`. The log lines
start with `FNV sky:`, one per game hour. The way of reading comes from New Vegas RTX 1.4.0.

### The game's original sky

A player can choose the game's own sky and weather in the menu (`rtx.skyMode = 0` with `rtx.weather.gameSky`). That sky has
no light of its own in the ray traced scene, so the proxy sends the light of the game's sun or moon as
`__sky.originalLight`: the direction, and the colour with the factor of the weather's picture settings, in linear light. In
rooms it sends none, because the light of the sky object is that of the room there.

`__sky.originalFog` is the fog the engine hands to its shaders at that moment (`BSFogProperty` of the world's scene), so the
weather, the hour and mods are in it. Its colour is read from the sky object, since the engine darkens the one of the fog
object while its own HDR picture is off. Rooms get none.

`__sky.originalStops` sets how strong that sky and its light are beside the lamps: +2 by day and -6.5 at night, with a slope
while the sun crosses the horizon. By day this is as strong as the ray traced sky, which the lamps and the exposure are set
for. The game's own nights are nearly as bright as its days, and only its colour pass makes them dark. With -6.5 a night is as
dark as in the game's finished picture.

`__sky.originalExposureBias` brightens the picture by up to 0.9 stops while the sun stands high (from 20 to 60 degrees). The
exposure meters that sky together with the ground, and the ground came out darker than in the game.
`FNV_PROXY_ORIGINAL_SKY=1,-10,0.5` gives other values for day, night and exposure.

### Under water

The game's water is murky because its shaders draw a fog, and while the camera is under water the engine puts the fog of the
water form in the place of the weather's (`Sky::UpdateFog`). The proxy sends that fog as `__water.fog`, together with the
height of the water's surface: the one of a placed pool, of the cell or of its world space. The runtime lays it over the
whole picture, as the game's shaders do, and also dims the sunlight and draws caustics below the surface. In the air the
value is empty.

The colour is one of the finished picture, and the runtime shows it at that level whatever the exposure is. While the game
runs, `rtx.skyBrightness` scales it. The log has a line starting with `FNV sky: under water` when the camera dives and one
when it comes up.

## The brightness of rooms

The game has no automatic exposure: its artists made dark rooms dark. The runtime's meter lifts them to the brightness of any
other scene, so vaults and caves came out two to four times as bright as in the game. `fnv_sky.cpp` asks the engine whether
the player is in a room (`TES`, +0x34) and sends two exposure settings when that changes: `rtx.autoExposure.halo.meanFloorEv`
-7 in rooms and -24 (off) outdoors at night, and `rtx.autoExposure.halo.compensationNightStops` -3 in rooms and -2 outdoors. A cell
of its own that takes the weather and light of the outdoors, such as a walled yard, counts as outdoors. The values are for
a scene set up as in `rtx.conf`; a conf with other outdoor values needs them here too.

Outdoors the picture gets darker as the light fades. The light levels between which that happens follow the sun:
`compensationDayEv` and `compensationNightEv` are 16 and 12 while the sun is lower than 10 degrees, and 12 and 8 from 40
degrees on. A rainy noon and a clear dusk have the same light, but the game draws the first nearly as bright as a clear
noon and the second far darker. In rooms they are 14 and 10.

By day the floor counts outdoors as well. The game's sky is as blue above a shaded yard as above the open desert, but the meter
brightened a picture that was mostly shade until the sky was white (Camp McCarran below its bridge, the Strip in front of The Tops).
`meanFloorEv` is -3 under a clear noon sky, falls with the sun's height (about -4 at 36 degrees, -5.4 at 15, off below the
horizon), and is 1 lower in cloudy weather and 5 lower in any other. Open ground is brighter than that, so nothing changes there.

`FNV_PROXY_ROOM_EXPOSURE=-6,-2.5` sets the floor and the stops for rooms, `off` leaves both settings to `rtx.conf`. The log
line is `FNV sky: in a room` or `FNV sky: outdoors`.

The game's lamps are sent the same way, with `rtx.hostCalibration.lightsEv` 0 in rooms and -3 outdoors at night. At -3 a street
lamp lights the ground below it at night and the lamp of the Pip-Boy reaches the ground in front of the player; at -7 neither shows,
and at -1 the haze in front of the eyes outshines the picture (the Strip and Goodsprings, 22 to 23 h). By day -7 fits
the original, so the value falls to -7 while the sun climbs from 5 degrees below the horizon to 5 above, in half stops. What glows keeps
the strength of the night: `rtx.hostCalibration.emissiveOffsetEv` rises from 0 to 4 at the same time. The glow of the weapon and the
Pip-Boy in the player's hands is set beside the exposure instead, so `rtx.hostCalibration.viewModelEmissiveReferenceExposure` falls from 16
to 1 to leave it as it was. In rooms at -7 the daylight that
comes in through windows and holes outshone every lamp: the hall of Doc Mitchell's house had a mean brightness of 26 with
daylight and 0.5 without. At 0 the lamps show where the game shows them, and the pattern of light and dark follows the game's
best (seven rooms at noon and at midnight). `rtx.hostCalibration.emissiveOffsetEv` is -4 in rooms. At -7
glowing surfaces would keep their strength outdoors, where bulbs and window panes were dull beside the lamps, and at -1 a coloured lamp
turns white (six rooms). `FNV_PROXY_ROOM_LAMPS=-2` sets another strength, `off` leaves the lamps to `rtx.conf`.

The lamp of the Pip-Boy is a few units from the weapon in the player's hands. By the inverse square law it lit a rifle 11 times as much as
the wall in front of the player, against 0.98 times in the game. The proxy sends `rtx.viewModel.minLightDistance`, 100 in rooms (measured
1.09) and 220 outdoors, where the lit ground is further away and the picture is brightened for the night. The original's rifle is matched at about 300
while the player looks ahead and at about 140 while they look at the ground.

## The weather

`fnv_weather.cpp` reports the weather of the game's sky (`TESWeather`) to the runtime, which shows the weather preset bound to
it (`rtx.weather.*`, files in `rtx-remix/weather`). During a change the game's own blend between the two weathers is used.

Three names go out, most specific first, and the first one that a preset's `weather.bindings` lists wins:
- the form id, such as `0010B5F9`;
- the plugin and the id inside it, such as `HonestHearts.esm:00E718`, which is the same in every load order;
- the kind: `fnv.clear`, `fnv.cloudy`, `fnv.overcast`, `fnv.haze`, `fnv.fog`, `fnv.dust`, `fnv.rain`, `fnv.storm` or `fnv.snow`.

The kind comes from the record itself (its flags, thunder, wind and fog distance), so weathers of mods have one without any
list. A weather flagged as fair counts as clear unless its fog ends within 20000 units: the game draws such weathers with a
blue sky and dark, clear hills (Searchlight, the Lucky 38's penthouse and the unused "hazy" weather, compared at noon).
The presets were made for the game's own weathers. A weather mod often changes those records and keeps their ids: one mod of the test list
moves the fog of 26 of them, up to ten times as far, and gives Big MT a yellow-green sunlight. So the proxy compares the record in the game with
the one the game came with (`src/trace/fnv_weathers.inc`, written by `tools/fnv/weather_table.py`) and reports the difference as factors over the
preset, through the runtime's `__sky.settings` and `rtx.weather.gameSky`: how far one sees in the fog (the distance at which the engine's fog
covers three quarters), the fog's colour and brightness, and the hue of the sunlight. Only the hue, since clouds dim the ray traced sun
already. A weather that a mod adds shows the preset of its kind with the hue of its sunlight. Without a weather mod nothing is sent. Fog that a mod
adds to a clear weather is not shown, since the preset of a clear weather has none.

A weather mod also sets how bright its day is, in two halves. One is the contrast and brightness of the game's colour pass, which runs over our
finished picture too. The other is a factor on the sunlight (`SunlightDimmer`), which the engine only takes for its HDR picture. One mod of the
test list has a sun twice as strong and a colour pass 0.7 times as bright: in the game its day is a little brighter than the original one, and
with only the first half it was half as bright. So the proxy works out the light on a surface in the sun as the engine would (even light + 0.7 x
sunlight x factor), compares it with the same sum for the game's own weather, or with a clear day of the Mojave for a weather that a mod adds, and sends the
difference as stops (`__sky.exposureBias`). Only by day and outdoors: such mods also make their nights much darker, and rooms have settings of their own.
`weather_picture.py` and `weather_light.py` of the test folder list these values for a plugin.

`FNV_PROXY_WEATHER=0` leaves the weather out. The log lines start with `FNV weather:`.

## The lamps

The game lights each object in its shaders, with the lamps nearest to it in shader constants, and never sets a light on the
device. Remix therefore saw no lamp at all: rooms and nights were lit by the sky and by glowing surfaces only.
`fnv_lights.cpp` reads the engine's own list of lights (`ShadowSceneNode`, world scene) at the end of every frame and sets the
lit ones on the device as point lights.

- The list holds every light from the moment it is made until it is taken away: placed lamps, muzzle flashes, explosions, the
  Pip-Boy's light, and the lights mods add. Being out of view only sets a mark on a light, so a lamp behind the player stays.
- A light the player carries hangs inside the body, which would keep all of it in, so it is moved to just in front of the
  eyes (in third person out of the body to the front). A light more than 70 units away from the player stays where it hangs:
  Pointlight Pip-Light, for example, lays out a beam of five lights up to 650 units ahead.
- A light counts as off when the engine takes it as off: hidden, out of the scene, black, or with a dimmer below 0.05. The
  dimmer scales the colour, so flicker and pulses come through. Lamps darker than one step of the display (1/255) count as
  off too: Goodsprings has five of them by day, and each took light samples away from the sun.
- The colours are display values: the game multiplies its textures with them as they are stored and shows the result. Remix
  takes a light's colour as linear, so each part is raised to the power 2.2. A usual lamp (0.99, 0.67, 0.43) then lights a
  white wall as warmly as in the game. Without this it gave nearly white light.
- The range is the lamp's radius, by which the game's shaders fade it out. The falloff is 16 / radius^2, which the engine
  writes into the lamps it makes. The falloff stored in a flickering light holds the state of the flicker and is not read.
- The game hangs the Pip-Boy's light inside the player's body, which stops no light in its shaders. Ray traced, the body keeps
  the light in. A light that hangs below the player's own nodes, from the game or a mod, therefore sits 1 unit in front of the
  eye in first person, and 20 units in front of the body in third person, as in New Vegas RTX 1.4.0.
- With more lamps than the device takes, the nearest ones go. `d3d9.maxEnabledLights = 128` in `dxvk.conf` raises the limit
  from 8.

`FNV_PROXY_LIGHTS=0` leaves the lamps out. The log lines start with `FNV lights:`.

### Lamps shut in

The game's lamps throw no shadows, so many of them were placed inside a solid thing: a lamp's housing, a burning barrel, a sign,
the ceiling. Path traced, such a lamp lights only the inside of its box. About 190 of the game's 7689 room lamps are placed like
that, among them nearly all lamps of the north sewers.

`fnv_shut_in.cpp` finds them while the game runs, so lamps and models of mods count too:

- A lamp that has stood still for 30 frames is looked at once. The solid shapes within 70 units (a metre) of it are taken from the
  engine's scene. Another 70 lamps are boxed in only by something wider, mostly niches and crawlspaces they are meant to light.
- The game moves a flickering lamp a little in every frame, which most burning barrels have. A lamp counts as standing still while
  it stays within 25 units of its first place, and its light begins farther out by the greatest distance it has swayed.
- Shapes that blend let light through and do not count. Shapes with an alpha test do count: the housings of many lamps have one for
  a few small holes, 1 % of the texture of a burning barrel and 7 % of that of a floodlight.
- The engine deletes the triangles of a still shape, and often its vertices, as soon as the graphics card has them (`0x00E6FA90`,
  called from the renderer's upload). `fnv_shapes.cpp` keeps a copy of what goes just before, with 16 bits for each number, and
  drops it when the engine deletes the shape. The log line `copies of ... still shapes` tells how much memory they take, at most 96 MB. Shapes
  with a radius above 3000 units are left out.
- 96 directions are followed from the lamp. It is shut in when 90 % of them are blocked and 45 % are blocked by the inner side of
  a shape or by a small shape. A lamp in a narrow room is surrounded as well, but by the front of large walls.
- The light of a shut in lamp begins where the shapes end: at the distance that covers 90 % of the directions, plus 5 units, at
  most 70 units and 0.7 of the lamp's reach. It goes to the runtime in the light's `Falloff`, which means nothing for a point
  light in Direct3D 9. `rtx.lightConversionPointLightRadiusFromFalloff` makes the runtime use it as the radius of the light,
  which then lights nothing inside that radius.
- The work takes at most 0.3 ms of a frame, and 3 ms in the first 90 frames after a new lamp, which hides in the loading of a place.

`FNV_PROXY_SHUT_IN_LAMPS=0` switches it off. The log lines start with `FNV lamps shut in:`.

## The player's settings

A few choices of this DLL stand in the runtime's menu, under Alt+X, General, Game Settings (`src/trace/fnv_player.cpp`). They are
registered through the host settings of the Remix API, which the bridge client passes on:

| Setting | Standard | The same as |
|---|---|---|
| Room Brightness | 0 | stops added to those of `FNV_PROXY_ROOM_EXPOSURE` |
| Live World Behind the Pip-Boy | on | `FNV_PROXY_PIPBOY` |
| The Game's Painted Light Beams | off | `FNV_PROXY_CARDS=keep` |
| Keep Rooms Whole | on | `FNV_PROXY_ROOMS=off` when it is off |
| Draw Every Object in Every Frame | off | `FNV_PROXY_STILL_SHAPES=every` |

What the player has changed is kept in `NewVegasRTX.ini` next to the game, one `name = value` per line. The file is gone when
everything is back at the standard, and it is read before the settings go to the menu. The menu's values are asked for only while it
is open and for 60 frames after that. When another mod has changed the part of the game a setting needs, the menu goes back to the old
value. With `FNV_PROXY_SETTINGS=0` there are no such settings. In a command file, `setting <name> <value>` does what the menu does.
The log lines start with `FNV player settings:`.

## Direct3D 9Ex

The game makes a plain Direct3D 9 device, but mods can move it to Direct3D 9Ex. The trace hooks a device made by
`Direct3DCreate9Ex` too, with `CreateDevice` or `CreateDeviceEx`, and its `PresentEx` and `ResetEx`.

## Which shaders the capture places

`tools/fnv/shader_census.py <Data/Shaders>` traces, for every vertex shader in the game's packages, which constants
reach the output position, and names them from the shader's constant table. It reads only. Result for
`shaderpackage019.sdp` (2026-12-21), the others are alike:

- 307 shaders reach the position through `ModelViewProj`: static meshes, grass, distant land, SpeedTree branches and
  fronds (`STB`, `STFROND`), distant trees, hair, water, decals, beams.
- 98 reach it through `SkinModelViewProj`: skinned meshes and skinned decals.
- 80 write a screen position without any constant: image space effects and the menu background.
- Not placed with these settings: `PARTICLE` (GPU particles), the four `PRECIP` shaders (rain and snow), all through
  `WorldViewProj` plus their own constants, and `SKYQUADSI` (an unnamed register).

113 shaders are shader model 1. The capture replays them too, but its change test counts every float constant for
them, so they are captured again whenever any constant changes.

## What to look for

- `rtx-remix/logs/remix-dxvk.log`:
  - `[AutoCamera] view ... projection ...` or `[AutoCamera] combined view and projection ...`: the camera constants
    were found. `[AutoCamera] no view and projection matrix found yet` repeats until a 3D scene has run for a few
    seconds.
  - `[WorldSpaceCapture] ...`: per vertex shader plans, and a warning when the device does not use hardware vertex
    processing (then nothing is captured).
- `FalloutNV_trace.log`: the first lines say which module the wrapper loaded and whether the camera position
  correction is on, and which game settings were changed (`FNV game settings ...`). `FNV: camera at ...` shows the first corrected views, and each report has an `FNV camera
  position` line. `==== exception` blocks name where the game crashed. `CreateDevice` gives the vertex
  processing mode the game asked for (World Space Capture needs hardware).
- The proxy watches draw calls only when asked to, since that costs time in each of the game's calls and memory for a copy of
  every dynamic buffer. The environment variable `FNV_PROXY_TRACE=1` turns it on, or a file `FalloutNV_trace_keys.txt` next
  to the exe. The rest of this point, `dump` below and the frame recorder (`docs/frame-tools.md`) need it.
  Every 600 frames: draws per frame,
  passes (render targets) of the last frame, state blocks, buffer locks. Shader families all show as `not-in-db`
  (FNV has no shader database). A file `FalloutNV_trace_dump.trigger` next to the exe dumps one frame draw by draw:
  buffers, the vertex shader's hash, registers c0-c7, view, projection, camera position, and the first four textures.
  With a file `FalloutNV_trace_keys.txt` next to the exe at the start, F10 does the same and F11 records a frame.
- With the environment variable `FNV_PROXY_FRAME_TIMES=1`, the log gets one line per 300 frames: the frame time, how long the game
  worked between two Presents, how much of that its render thread really ran on the processor, and how long it waited in
  Present (median, 95th percentile and maximum), then the averages of the slow frames alone. It shows whether an uneven
  frame rate comes from the game or from Remix. A long `game` with a short `busy` is a wait inside a draw or lock call.
- With the environment variable `FNV_PROXY_COMMANDS=1`, the game runs the lines of a file `FalloutNV_trace_commands.txt`
  next to the exe as console commands, without opening the console, and deletes the file once it has read it. The line
  `status` writes `test status: menus <ids> | cell <id> indoors/outdoors` to the log instead. Test scripts use it, since
  typing into the console with sent keys can miss a key and leave the console open. What the game answers (an unknown name, a
  value) is in the log as `answer:` lines. A line `FAULT <code> at <address>, called from ...` names an error inside the command,
  which Windows would swallow in silence. Calls of the console that a mod has redirected are named once at the start. Off without
  the variable.
- With `NewVegasRTX-Reporter.exe` beside `d3d9.dll`, a zip with all logs lies in `rtx-remix/logs/archive` when the game has ended
  (`docs/problem-report.md`). Automated runs with `FNV_PROXY_COMMANDS=1` make none, unless `FNV_PROXY_REPORTER=1` is set.
  `FNV_PROXY_REPORTER=0` leaves it out in any run.
- In the same command file, `dump <n>` writes the next n frames draw by draw, each with its list of passes at the end.
  Lines of one file run in the same frame, so `dump 6` and `activate player` together show the frames in which a menu
  opens. Each draw names its pixel shader by the hash that `tools/fnv/shader_hashes.py` prints.
- `turn <degrees> <n>` in the command file turns the player by the same angle in each of the next n frames, so that every frame of
  a recorded turn has a known view, whatever the frame rate is.
- `gamescreenshot` runs the game's own screenshot function and saves `FalloutNV_trace_screenshot.bmp`.
- `savepicture` takes the picture of a save, without a save, as `FalloutNV_trace_savepicture.bmp`.
- `unattended` in the command file marks the game's tips as seen and turns the idle camera off, so that neither gets into the
  pictures of an automated run. Send it once after a game is loaded.
- `interface on|off`, `god on|off`, `ai on|off` and `collision on|off` set what the console's `tm`, `tgm`, `tai` and `tcl` only
  flip, and answer with the state before and after. `tm` hides ALL menus (Pip-Boy, terminals, message boxes), so pictures without
  health and compass use `hud off`, which hides that display alone and keeps it hidden after a load. `status` ends with this state,
  the game's speed, hour and weather, and the player's place and view.
- `freeze on|off` stops people, effects, particles and animations, as `tfc 1` does, while the player's view stays free. For
  pictures that have to be the same in two runs.
- `boxes off` in the command file closes the open message box and holds back further ones, `boxes on` shows them again.
- `lift 700` in the command file puts the player 700 units above its place. With `tcl` before it the player stays there.
- `rtx.<option> = <value>` in the command file, written as in `rtx.conf`, changes an option of the runtime while the game runs. The
  log says `NOT TAKEN` when the runtime refuses it. It lasts until the game closes.
- `livebackground on` in the command file makes the game draw the picture behind an open menu again in every frame, as mods
  that show the live game there do. `livebackground off` ends it. The loading screen is left out, since the game stops for good there.
- `livepipboy on` and `livepipboy off` do the same for the Pip-Boy alone ("The Pip-Boy").
- `stayactive on` in the command file keeps the game running without its pause menu while another window has the keyboard, for
  tests of what Windows does with pictures of a window without focus. `stayactive off` ends it.
- `hang <seconds>` in the command file stops the game's main thread for that long, for tests of the problem report. `crash` ends the
  game with a write to memory that is not there, for the same tests.
- `FalloutNV_trace_skip.txt` next to the exe, with vertex shader hashes as the dump prints them (one per line), leaves
  out the draws of those shaders while the file exists. It shows in one run what a layer adds to the picture.
- In game: the scene path traced and staying in place while the camera turns and while the player walks. Geometry
  that follows the camera or swims means a camera constant was missed. A world that shifts while walking means the
  camera position did not reach the runtime.
