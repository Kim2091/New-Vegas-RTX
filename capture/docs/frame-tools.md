# Frame tools

They answer "what does the game really draw here, and does Remix take the right thing from it?" from one recording, without
starting the game again for every question. They know nothing about a particular game.

| Tool | What it does |
|---|---|
| Recorder, in the proxy `d3d9.dll` | writes whole frames with everything every draw used to one `.framecap` file |
| `framecap_replay.exe` | draws such a file again on any `d3d9.dll`, and measures where each draw's picture comes from |
| `tools/framecap/framecap.py` | lists and explains the draws, exports textures and pictures, compares pictures, names the draws a replay gets wrong |
| `tools/framecap/check.py` | compares what Remix took for each draw with where its picture really comes from, and sorts what is wrong by cause and size on the screen |
| `tools/framecap/shader_probe.py` | says what a pixel shader makes its picture of: colour textures, how they are mixed, tints, opacity; for a recorded draw or any shader file |
| `tools/framecap/offscreen.sh` | runs the replayer without a screen and without the graphics card |
| `tools/framecap/tests.py` | tests all of the above with a scene whose truth is known |

Build everything with `./build-linux.sh`.

The usual way through them, for one place in a game:

1. Record a frame there with Remix running, together with the runtime's draw list (see "What Remix took").
2. `framecap_replay --remix-filters` draws it again, and `framecap.py reproduced` says which draws can be trusted.
3. `framecap_replay --measure` finds out where each draw's picture comes from.
4. `check.py` holds that against the draw list.

## Recording

With the proxy next to the game's exe, create a file `<exe name>_trace_record.trigger` next to the exe, with the number of frames in it. Or press **F11** to record the next frame, when a file
`<exe name>_trace_keys.txt` was there at the start (the keys are off for players). The result is
`<exe name>_trace_<date>_<time>.framecap` in the same folder; it has the ending `.part` until it is complete. The trace log
says when a recording started and ended, and lists what could not be read.

The game stands still while a frame is recorded. A file holds, for each draw: both shaders, all their constants, all render, sampler and texture stage
states, transforms, lights, targets, viewport, scissor, and the vertices, indices and textures it used. Equal data is stored once.
Render targets are stored with what they held when the recording first used them. Copies between targets, clears
and fills are recorded too, and at the end of every frame the finished picture.

The recorder sits below the proxy's other hooks, so it sees what the next `d3d9.dll` receives: behind the bridge, that is what
Remix gets. Without `d3d9_remix.dll` next to the proxy, the game runs on the system's Direct3D, and the finished picture in the file is the game's own.
With Remix it is the path traced one.

### What it cannot record

- The contents of default-pool textures that the CPU cannot read (filled with `UpdateTexture` or `UpdateSurface`), and of depth
  buffers. `framecap.py info` lists them. A replay fills them with a flat grey and says so.
- State changes between draws that act by themselves, such as the depth copy some drivers trigger through the
  point size state. Queries, gamma ramps, cursors and palettes are not recorded.
- Frames shown through an additional swap chain, and games that create their device with `Direct3DCreate9Ex`.

### What the bridge client answers

The recorder reads the state back from the device, so it depends on the bridge client's answers. `tests.py --bridge FOLDER`
asks more than 500 questions on plain Direct3D and through the bridge in that folder (`src/testhost/answers.cpp`) and compares the
answers, also those of the depth formats and the depth copy (`INTZ`, `RESZ`) that mods such as Depth Resolve use; `tests.py --answers FOLDER` does only that. Run it after every change to the bridge client, and add a question
there when a game or mod turns out to rely on an answer nobody checked.

Remix Plus answers all of them like Direct3D since `ba6e250c46b`, except that it accepts two locks that Direct3D refuses,
because the runtime takes the upload: a default-pool texture that is not dynamic, and a render target that is not lockable.
The recorder still works around the wrong answers of older bridges: the viewport and scissor rectangle after a new first
target, random contents of volumes and of surfaces nobody wrote to, and two objects for one back buffer.

## Looking at a recording

```
framecap.py info FILE                    what is in the file and what is missing
framecap.py list FILE --names Data/Shaders [--target 4] [--vs SLS2100] [--blended]
framecap.py show FILE 512 --names Data/Shaders
framecap.py textures FILE out/ 512       the textures of draw 512 as PNG
framecap.py pictures FILE out/           the finished picture of each frame
```

Draws are numbered through the whole file, from 0. Textures and targets have numbers with a `#`. `--names` takes the shader folder of a Gamebryo game,
or a text file with a hash and a name per line; the hash is the one Remix prints for a shader.

## Drawing it again

`offscreen.sh` runs a 32-bit program in Wine, on DXVK and a software Vulkan driver, with an invisible X server. It needs Wine,
Xvfb, Mesa's lavapipe and a 32-bit DXVK `d3d9.dll` (by default the one in Steam's Proton).

```
offscreen.sh build/release/framecap_replay.exe FILE --out DIR
framecap.py png DIR/frame0.fcimage frame0.png
```

The result is the picture plain Direct3D 9 makes of the recorded draws. Its first lines name the `d3d9.dll` it draws on: one next to `framecap_replay.exe`,
such as the proxy, is loaded before the system's. Useful options (all: run it without arguments):

- `--skip 12,40-55` and `--only 12` leave draws out, to find which draw makes something in the picture;
- `--stop 512` shows the target of draw 512 right after it;
- `--pixel 700,400` lists every draw that changes that pixel, with the bytes before and after;
- `--shaders DIR` takes the shader of blob 37 from `DIR/37.shader`, to try a mod's shader on the recorded draw;
- `--remix-filters` samples every texture with at least 8x anisotropic filtering, as the Remix runtime does on its own. A recording made
  with Remix in between and its raster picture only look the same with it;
- `--loop 0 --show`, started next to the bridge and runtime, plays the frame through Remix over and over.

Lines that end in "N times" at the end of its output name everything that could not be replayed as recorded. Without such lines,
the replay had all it needed. Runs of `offscreen.sh` wait for each other, so several can be started at once.

### Does the replay show the same?

```
framecap.py reproduced FILE DIR MEASURED --names Data/Shaders
```

compares the replayed picture in `DIR` with the recorded one, using the map of draws in `MEASURED` (both can be the folder of one
`--measure` run), and names every opaque draw that looks different. It compares averages of 8 x 8 pixels, so single pixels that fall the other way
at an edge do not count, and it follows the game's last copy to the screen back to the target the scene was drawn into. A draw that shows on fewer
than 64 pixels is listed but not judged. Blended draws have no pixels of their own: for them it lists the places that differ. The recorded picture must
be the game's own, so this needs a recording without ray tracing (`rtx.enableRaytracing = False`). Exit code 1: something differs.

### Measuring

`--measure` draws every draw again several times, on the same pixels and against the same depth, with one input changed, and writes
`measure.jsonl`: one line per draw.

- `covered`: the pixels it covers at that point of the frame; `mean`: its average colour and alpha, before blending;
  `covered_untested`: the same without the alpha test.
- `samplers`: for each texture, how much colour and alpha change (0 to 1) when the texture is replaced by its own average, and by
  white. A texture that changes nothing does not matter, whatever the shader looks like. `carries` is the share of the draw's light that
  is gone when the texture is black.
- `together`: the share of the light that is gone when all flat textures are black at once. Textures that multiply each other lose no more together than the
  strongest one alone. Layers that are mixed each add their part: when `together` is clearly more than the largest `carries`, no
  single texture can stand for the draw.
- `vertex_color`, `vertex_alpha`: the same with the vertex colour's rgb, or its alpha, set to one. `alpha_without_vertex` is the average
  alpha of the draw then.
- `looks`: the plain texture drawn with each texture coordinate the shader has, compared with the real picture's fine detail.
  1 means it shows the same detail. `input` is the coordinate from the vertex buffer, before the vertex shader. The last number is the
  opacity the plain texture has there. When `detail` is below 0.01 there is no detail to compare, and the likeness says nothing.
- `owners_target*.fcowner`: which opaque draw is seen at each pixel; ask with `framecap.py at DIR X Y`. It holds the last frame of the file.

## What Remix took

The Remix Plus runtime writes what it does with every draw of a frame to `draw-list.jsonl` in its log folder when
`rtx.worldSpaceCapture.drawListIntervalFrames` is set: path traced, raster or left out and why, which texture and coordinate became the
colour, whether vertex colour and vertex alpha count, factor, categories. Copy the file away when the recording is done, since it is written again
every so many frames.

```
check.py FILE MEASURED draw-list.jsonl --names Data/Shaders
check.py FILE MEASURED --assume first      without a list: as if Remix took the first texture of every draw
```

The recorded frame and the listed one need not be the same frame, only the same view: the draws are paired by their order, shaders and
triangle counts. Pairs whose textures contradict the rest are given up. The answer is a share of the screen for each cause:

- another texture shows than the one taken, or none was taken, or the one taken does not reach the picture;
- it is the right texture at another coordinate;
- the picture is a mix of textures and one was taken: with the share of the light each carries. Ground the runtime bakes is made of
  several (`ground_paints` in the list), so there it is a texture that shows and is not among them;
- a second texture, such as a light map, darkens or tints it;
- a normal map, or the vertex colour, matters and was not taken;
- the draw is more or less see-through than in the picture, and whether the vertices' alpha or the shader's maths and constants cause it.

"Cannot tell" means the picture has too little detail to follow or the draw is not in the list. `--draw N` prints all it knows of one draw,
`--json FILE` every verdict, and `--limit P` makes the exit code 1 when more than P percent of the screen is wrong, to guard a setting that works.

What it does not judge: the brightness and tint of a surface, since the game's picture has light in it; whether a cutout has the right shape;
texture coordinates a pixel shader changes for every pixel (parallax), which are compared as if it did not; draws from user memory have no
vertex colour measurement; draws of all frames but the last.

It looks at the target as big as the finished picture that has the most draws, and says so when another one has more; `--target` picks one.
It decides by likeness and by thresholds (constants at the top of the file). A normal map is told by its texels, never by its sampler or name, since
a mod can bind it anywhere; one stored as a grey picture and its alpha also needs a shader that does not use it as a colour. A coordinate only counts
when the shader's own text can feed it to that texture: without this, about one in seven best matches in the New Vegas recordings was chance.

## What a shader does

```
shader_probe.py FILE 2096 --names Data/Shaders       the pixel shader of a recorded draw, with that draw's constants
shader_probe.py Data/Shaders SLS2001                 a shader file, or a folder of shader files or packages
```

It runs the shader on 256 made up inputs, changes one input at a time and looks at what becomes of the result. For a recorded draw half of them use
texels of the draw's own textures. It looks for no known instruction patterns and no names, so it treats a mod's shader like the game's. For a layered
ground of New Vegas:

```
  colour texture s0 (BaseMap[0]), read at TEXCOORD0
  ...
  mixed: s0 x COLOR0.x (the vertices' TEXCOORD1), s1 x COLOR0.y (the vertices' TEXCOORD1), ...
  changes the light, not a colour: s7 (NormalMap[0]), ...
  the colour is multiplied by: TEXCOORD1 (the vertices' COLOR0)
```

Here the vertex colour travels as a texture coordinate, and what arrives as `COLOR0` are the weights of the layers. For a recorded draw it follows
each input back through the vertex shader to the vertices.

- A colour texture is one the picture follows in a straight line, its red in the picture's red. One it follows otherwise, such as a normal map,
  "changes the light". One whose single channels change the whole picture, such as a weight map or a mask, "says how much".
- Two textures are "mixed" when the picture loses the sum of both without them, and "multiplied" when it loses no more than without one.
- "The colour is multiplied by" names what scales all of it, which can be a light's colour as well as a tint: from the shader alone the two look the same.
- Constants matter: a game can turn its vertex colour or fog off with one. For a shader file they are made up, so look at a recorded draw where it counts.
- Subroutines, loops with a loop register, registers chosen by an index and texture coordinates used as numbers in `ps_1_x` are not run; it says so.
- When no texture shows in a straight line, it looks for the last value before a curve over the finished colour, such as a tone curve, and says so.
- What it cannot see: a texture that only moves where another one is read, as ripples on water do; a paint that wins only where the draw reads its weight map
  and nowhere in the samples; what depends on the real values of the vertices, such as an interface's fading.

How right it is, held against the measured pictures (draws; "shows" counts draws where one texture clearly does):

| | The texture that shows | Mixes | Normal maps | Vertex colour |
|---|---|---|---|---|
| New Vegas, 3 frames, which it was developed on | 525 of 526 | 1,459 of 1,462 | 1,314 of 1,315 | 1,362 of 1,404 |
| Another game, one scene, which the rule for tone curves was written on | 89 of 103; 4 more are shadow maps or masks and called so | 140 of 140 | 24 of 24 | 10 of 11 |
| The same game, 4 other views, looked at only afterwards | 296 of 322; 20 more are shadow maps or masks and called so | 561 of 562 | 191 of 201, the rest is water | 4 of 4 |

The rows of the other game leave out the interface, where it is often wrong. In New Vegas it was also right about the opacity in all 1,209 draws where it could predict one.

```
shader_probe.py Data/Shaders --analysis shader_answers
```

asks the Remix runtime's own shader analysis about the same shaders and counts where it is right, has no answer or is wrong: about the colour texture, normal
maps, mixed textures and the vertex colours. `shader_answers` is built by `tools/shader_answers/build.sh` in the runtime's repository. Run it before and after a
change to the analysis, and on a mod's shaders. It also counts how many of the shaders the runtime can already run on the CPU itself, whether that gives the
same result as here, and how many have an instruction it cannot follow. Exit code 1: the analysis was wrong somewhere, or ran a shader to another result.
The analysis has no way to say "a mix of two textures", so for those shaders no answer is the best it can give.

The constants are made up here. A shader that is switched by its constants can have an answer in a game and none here, or the other way round.

## Tests

```
tools/framecap/tests.py [--bridge FOLDER] [--shaders Data/Shaders]
```

The test program (`src/testhost`) draws 20 things of which the truth is known: a normal map in front of the colour texture, a
coordinate scaled in the vertex shader, a light map with its own coordinate, mixed layers, smoke faded by vertex alpha, instances, fixed function, textures
that change within a frame, and more. The tests record it through the proxy, replay it, and want the program's picture, the
recorded and the replayed one to be the same; one texture is made so that the recorder cannot read it, and there the replay
must differ and say so. The measurements must agree with the truth, the checker must name each mistake planted in a
right draw list and stay quiet about the right one, the probe must explain the scene's shaders and some written like a game's, damaged files must be refused, and the shader text must assemble to the
same instructions again. With `--bridge`, a folder with `d3d9_remix.dll` and `.trex/NvRemixBridge.exe`, the same runs through the real bridge
with plain DXVK behind it.
