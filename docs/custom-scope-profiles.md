# Custom scope profiles for modded weapons

This guide shows how to make a scope profile (a lens file) for a weapon that
doesn't have one, such as a scoped weapon from a weapon mod, and how to keep it
as your own small mod. You don't need to edit any files by hand: the scope
editor in the Alt+X menu writes the file for you.

For every key a lens file can hold, see
[Scope presets for mod authors](scope-presets-for-mod-authors.md).

## Do you need a profile at all?

Often you don't. When you aim a scoped weapon, New Vegas RTX measures the scope
on the weapon's own mesh and places the lens there, and a weapon without a
profile gets a default telescopic lens. A profile is for when you want:

- a different reticle, glass tint, zoom range or field of view,
- night or thermal vision on that weapon,
- a red dot or holographic sight (`reflex`) instead of a telescopic scope,
- a lens in the right place when the automatic fit gets it wrong, or can't fit
  the scope and leaves the game's own scope.

## If the path-traced scope doesn't appear at all

When a modded weapon shows the game's own 2D scope, New Vegas RTX couldn't
place a lens on it. You can't adjust a lens you can't see, so start from a
profile that is close instead:

1. **Check the reason.** Open `rtx-remix\logs\remix-comp.log` (MO2: in
   overwrite) and search for `Scopes: fit for`. The line for your weapon names
   its EditorID and ends with `no lens:` and the reason, for example that the
   fit wasn't confident or the mesh couldn't be read. If it says no scope
   presets are installed, install the New Vegas RTX Scopes download first.
2. **Copy the closest vanilla profile.** A modded weapon is often based on a
   vanilla one. Take that weapon's profile from the Scopes download (for a
   marksman carbine variant, `WeapNVMarksmanCarbine.ini`) and save a copy
   under your weapon's EditorID, in your own subfolder:
   `Data\Config\NewVegasRTX\Scopes\MyScopes\<YourWeaponEditorID>.ini`
   (see step 6 below for the folder).
3. **Start the game and aim.** If the weapon uses the same or a similar mesh,
   the copied geometry passes the check against the mesh and the path-traced
   scope appears. Then fine-tune it with the steps below.

The EditorID is also shown in the Scope editor's status line while you aim,
even when no lens is up.

If no vanilla weapon is close, set **Eyepiece X / Y / Z** and the other
geometry sliders by hand as in step 3, starting from the values in a similar
profile, then save.

If the copied or hand-set geometry still fails the check against the mesh (the
log line ends with `the file's geometry fails the mesh check`), turn on
**Force this geometry** in the Scope editor, or add `Fit = force` to the
profile's `[Lens]` section. The lens then uses the profile's geometry without
any check, so lower the weapon and aim again, then adjust the sliders until it
sits in the scope. The log warns each time a forced lens is used.

## 1. Find the weapon's profile

1. Equip the weapon and aim through the scope.
2. Press **Alt+X** and open the **Scope editor** section.
3. The status line at the top names the weapon's EditorID and its installed
   weapon mods, and says where the lens comes from: a profile file, the fit
   from the mesh, or nothing yet ("no lens entry; changing a value creates
   one").

Keep aiming while you edit: changes show in the scope right away.

## 2. Set the look

Change the optics and the look with the sliders and lists:

- **Kind:** `telescopic` for a magnified scope, `reflex` for a red dot or
  holographic sight.
- **Magnification:** 0 keeps the game's zoom for the weapon.
- **Zoom: minimum** and **Zoom: maximum:** the range the mouse wheel zooms
  through. Leave both at 0 for a fixed zoom.
- **Field stop (degrees):** how wide the view through the scope is.
- **Reticle**, its color, glow (**Reticle radiance**; 0 is a dark reticle) and
  line width. `dot` and `circledot` suit reflex sights.
- **Glass tint**, **Glare strength** and **Dirt strength**.
- **Vision mode:** the mode the scope starts in (none, night or thermal). The
  **Vision key** toggles choose which modes **N** cycles through in game.
- **Highlight hostiles** outlines hostile actors in the lens.

If you edited a profile file by hand while the game runs, **Reload scope
files** reads them again (unsaved changes in the editor are dropped).

## 3. Fix the lens position (only if it's wrong)

If the scope image sits in the wrong place, is too small for the tube, or the
game's own scope still shows, adjust the geometry:

| Slider | What it moves |
|---|---|
| **Eyepiece X / Y / Z** | the center of the rear glass, the one you look into. X points toward the muzzle, Y up. |
| **Axis X / Y / Z** | the direction the scope looks, from your eye toward the front glass. Usually 1, 0, 0. |
| **Up X / Y / Z** | which way is up for the reticle. Usually 0, 1, 0. |
| **Eyepiece radius** | the size of the rear glass. Make it match the tube's opening. |
| **Objective distance** | how far the front glass is from the rear glass, along the axis. |
| **Objective radius** | the size of the front glass. |
| **Eye relief** | how far behind the eyepiece your eye sits (5.6 is about 8 cm). |

Values are in game units (about 1.43 cm each), in the weapon model's own space,
so they stay right however you hold the weapon.

Turn on **Show the lens in the world** at the top of the Scope editor to see
the geometry drawn over the game while the menu is open: the eyepiece and its
radius in cyan, the axis in yellow, the reticle's up in green, the front glass
and its radius in magenta, and the eye point in orange. The part a slider
moves lights up while you drag it. It needs a lens up: aim, or hold the weapon
at the hip with **Scope lens at the hip** on. While you aim, the eye point sits
on the camera, so the top-left line gives the camera's distance from it
instead. The toggle is not saved.

Tips:

- Change one slider at a time, in small steps, and watch the scope.
- Get the eyepiece center right first, then its radius, then the front glass.
- If the front glass ends up inside the scope's own geometry, the image turns
  black: increase **Objective distance** until it sits just past the front of
  the scope.
- **Use the fitted geometry** puts the geometry back to what the mesh fit
  measured, if you made it worse.
- **Log the scope fit** measures the mesh again and writes what it found to
  `remix-comp.log`, with the reason it accepted or turned down each candidate.
  That helps when the fit picks the wrong part of the weapon.

Once you move a geometry slider, your values win over the automatic fit for
this weapon, as long as they pass a check against the mesh. Your eyepiece must
sit in an opening, nothing may block the view from your eye to it, and there
must be free space ahead of the front glass. If they can't pass it (the
game's scope comes back), turn on **Force this geometry**: your values are then
used without the check (`Fit = force` in the saved profile).

## 4. Weapon mods

Weapon mods can change the scope, for example a scope mod or a different
barrel. A profile can hold separate settings for each combination of installed
weapon mods:

- With **Only for these weapon mods** off, your edits apply to the weapon with
  any mods.
- With it on, they apply only to the combination installed right now. Everything
  you don't change still comes from the weapon's main settings.

To cover a weapon whose scope only appears with a weapon mod, install that mod,
aim, and save with **Only for these weapon mods** on.

## 5. Save

Press **Save scope**. The profile is written to:

`Data\Config\NewVegasRTX\Scopes\<EditorID>.ini`

Where the file actually lands depends on your mod manager:

- **MO2:** in your **overwrite** folder, under `Config\NewVegasRTX\Scopes\`.
- **Vortex or a manual install:** in the game's `Data\Config\NewVegasRTX\Scopes\`
  folder.

## 6. Keep it as your own mod

Move your profiles out of overwrite (or out of the game's `Data` folder) into a
mod of their own, so updates and reinstalls don't lose them:

1. Make a mod folder, for example `My Scope Profiles`.
2. Inside it, put the files in a **subfolder** of the Scopes folder:
   `Config\NewVegasRTX\Scopes\MyScopes\<EditorID>.ini`
3. Install or enable it like any other mod.

The subfolder matters. A file in a subfolder wins over a file with the same
name directly in the `Scopes` folder, which is where the New Vegas RTX Scopes
download puts its profiles. Between two subfolders, the one whose name sorts
last alphabetically wins, so name yours `zz_MyScopes` if it has to win over
another mod's profiles. The winning file is used whole; it isn't merged with
the other one.

To share your profiles with others, zip that mod folder. Name the weapon mod in
the description so people know which weapons it covers.

## Troubleshooting

`rtx-remix\logs\remix-comp.log` (MO2: in overwrite) says, for each weapon:

- which profile file it used: `Scopes: lens file for <EditorID>: <path>`,
- what the fit measured and what it decided: `Scopes: fit for <EditorID> ...`,
  ending with `file geometry`, `fitted geometry`, or `no lens: ...; the game's
  own scope stays` and the reason.

Common problems:

- **The game's own scope still shows:** the fit wasn't confident and the
  profile has no geometry, or its geometry failed the check against the mesh.
  Set the eyepiece and the objective by hand, then save. If the check still
  turns them down, turn on **Force this geometry** (`Fit = force`).
- **The scope image is black:** the front glass is inside the scope's
  geometry. Increase **Objective distance**.
- **The image is too small or too big for the tube:** adjust **Eyepiece
  radius**.
- **My profile is ignored:** check the file name. It must be the weapon's
  EditorID (as shown in the editor's status line) with `.ini`. Characters other
  than letters, digits, `_` and `-` become `_`. Also check that no other mod's
  subfolder sorts after yours.
