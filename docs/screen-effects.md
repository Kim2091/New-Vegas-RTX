# Screen effects from the game

New Vegas draws a set of full-screen effects after the 3D scene: fades to
black or white, the blur and double vision when you are hit hard, the colour
of night-vision scopes, chems and injuries, the blur toward an explosion, and
the slow look of each weather and place (its saturation, contrast, brightness
and tint). The game's own shaders for these do not run on the path-traced
picture, so without help none of them show.

The mod reads the values the game computes for these effects every frame and
hands them to a Remix effect file, `fnv_imagespace.remixfx.slang` ("New Vegas
Screen Effects" in the Remix menu under External Effect Files). The effect
redraws them on top of the path-traced picture with the same math as the
game's shaders. The game's own eye adaptation is not used: Remix adapts the
exposure itself.

## Files

The effect ships in `assets/remix-shaders/` in this repo and goes to
`<game>/remix-shaders/` in a release, with the prebuilt `.spv` files next to
it (one per pass). The runtime loads the `.spv` files when they are present
and only compiles the `.slang` file when they are missing or older than it.
A git checkout gives every file a new time, so after building or copying the
release make sure the `.spv` files are not older than the `.slang` file
(rebuild them or `touch` them last); otherwise players without `slangc.exe`
see "Source is newer than cached SPIR-V" and no effect.
`tools/remixfx/build_spv.sh` rebuilds them with the runtime's own compiler
options (`SLANGC=<path to slangc>`). A cold compile of all seven passes takes
about 0.1 s each.

## Options (`[ScreenEffects]` in remix-comp.ini)

| Option | Default | What it does |
|---|---|---|
| `Enabled` | 1 | The short effects follow the game. 0 turns the effect off. |
| `GameLook` | 1 | Gives the weather's and location's look to Remix's colour grading (`rtx.tonemap.gameGrade`), on top of the colour grading preset. The mod's rtx.conf sets that preset to None, so the colour comes from the game place by place; with `GameLook=0`, set `rtx.tonemap.gradePreset = Warm Amber` for the old fixed look. |
| `GameLookStrength` | 1.0 | How much of that look, 0..1. |
| `Glow` | 0 | The effect adds the game's glow around bright parts. Remix has its own (`rtx.bloom`); use one of the two. |
| `GlowStrength` | 1.0 | Multiplies the game's glow amount, 0..8. |
| `AllPresets` | 1 | The effect also runs on the Medium and Low presets, which turn Remix's optional post effects off (`rtx.postfx.external.runGameDrivenWithPostFxOff`). |
| `LogValues` | 0 | Writes the game's values to remix-comp.log every 0.1 s while an effect plays. |

Why these defaults: the short effects are feedback the player is missing
today, so they are on. The game's look changes the whole picture and sits on
top of the shipped colour grading preset, and the glow competes with Remix's
own bloom; both are left off until they are compared in game.

## How the game's values are split

The game folds three things into one set of values each frame: the base look
of the place, the weather's look, and what short effects (modifiers) add. The
mod splits them like this:

- While no short effect plays, the values are the slow look. The mod follows
  them (smoothed over half a second) and, with `GameLook` on, sends them to
  the colour grading.
- While an effect plays, the slow look is held, and the effect gets only what
  the modifier adds: ratios to the held look for saturation, contrast and
  brightness, the extra tint, and the fade. After 30 s of a lasting effect
  (for example a scope zoomed in for long) the held look slowly follows
  again.

| Game value | Goes to |
|---|---|
| Saturation, contrast, brightness (base and weather) | Colour grading (`GameLook`) |
| The same values, changed by a modifier | The effect, as a ratio |
| Tint of the place or weather | Colour grading (`GameLook`) |
| Tint added by a modifier (night vision, chems, rads) | The effect |
| Fade colour and amount | The effect |
| Full-screen blur (damage, chems) | The effect |
| Double vision (hit hard) | The effect |
| Radial blur (explosions, some chems) | The effect |
| Glow amount (interior / exterior) and size | The effect (`Glow`) |
| Eye adaptation | Not used |
| Depth of field, motion blur | Not used yet |

## Where it reads from

The values come from the game's image-space manager and the list of active
modifier instances. The addresses are for the 1.4.0.525 executable (GOG,
Steam, and Epic after the patcher); on any other version the feature stays
off and says so in remix-comp.log. Nothing is sent while the game loads.

The HUD and menus are drawn after the path-traced picture in New Vegas, so the
effect does not tint or blur them.
