"""Writes the test cell's JIP LN script-runner script, nvse/plugins/scripts/gr_NVRTXTestCell.txt.

JIP's script runner compiles gr_ files once at game start (main menu) as a temporary script; the file registers
event handlers (xNVSE lambdas) and does nothing unless xNVSE 6, JIP LN and NVRTXDevTestCell.esp are loaded. Every
form of the ESP is addressed with GetFormFromMod from the build's allocator, vanilla forms the same way from
FalloutNV.esm.

Each handler is self-contained: it looks up the forms it needs with GetFormFromMod when it runs and reads none of
the temporary script's variables, which end with it. Shared state lives in JIP temporary aux variables on the player.

Parts:
  * Fill: the first activation of an empty item hall crate fills every empty crate from the loaded forms
    (GetLoadedTypeArray), skipping unplayable and nameless ones. Weapons are split by weapon type and projectile
    count; the scoped crate takes weapons with a scope or a scope mod, with their three mods and 500 rounds.
  * By plugin: a pad shows a paged list of the loaded plugins; the chosen one's items refill the "by plugin" crate.
  * Impact readout: a player projectile hitting a target shows its offset in the target's plane (right / up, cm
    and mrad) and appends "x y z target weapon projectiles bar" (game units, form IDs in hex, the lane's pass bar
    in mrad) to Data\\Config\\NewVegasRTX\\AimCheck\\impacts.txt.
  * Pads: teleports, precision mode, the impact log, ammo, weapon mods, time of day, weather, frozen time and the
    light box.
  * Diagnostics (on unless built with --no-diagnostics): each step prints to the console and appends to
    Data\\Config\\NewVegasRTX\\AimCheck\\testcell.log.
"""

import os

PLUGIN = "NVRTXDevTestCell.esp"
IMPACT_FILE = "Data\\Config\\NewVegasRTX\\AimCheck\\impacts.txt"
DIAG_FILE = "Data\\Config\\NewVegasRTX\\AimCheck\\testcell.log"
SCRIPT_PATH = os.path.join("nvse", "plugins", "scripts", "gr_NVRTXTestCell.txt")

# Form types (xNVSE GameForms.h order).
TYPE_ARMO, TYPE_BOOK, TYPE_MISC, TYPE_WEAP, TYPE_AMMO = 24, 25, 31, 40, 41
TYPE_KEYM, TYPE_ALCH, TYPE_NOTE, TYPE_PROJ, TYPE_IMOD = 46, 47, 49, 51, 103
TYPE_CHIP, TYPE_CCRD, TYPE_CMNY = 108, 115, 116
SCOPE_EFFECT = 14  # weapon mod effect: scope
OTHER_TYPES = [(TYPE_IMOD, "IMOD"), (TYPE_AMMO, "AMMO"), (TYPE_ARMO, "ARMO"), (TYPE_ALCH, "ALCH"),
               (TYPE_MISC, "MISC"), (TYPE_CHIP, "CHIP"), (TYPE_CCRD, "CCRD"), (TYPE_CMNY, "CMNY"),
               (TYPE_KEYM, "KEYM"), (TYPE_NOTE, "NOTE"), (TYPE_BOOK, "BOOK")]


def mine(form_id: str) -> str:
    return f'(GetFormFromMod "{PLUGIN}" "{form_id}")'


def vanilla(form_id: int) -> str:
    return f'(GetFormFromMod "FalloutNV.esm" "{form_id & 0xFFFFFF:06X}")'


def num(x: float) -> str:
    """A short decimal without a negative zero."""
    text = f"{x:.6f}".rstrip("0").rstrip(".")
    return "0" if text in ("-0", "") else text


class Script:
    """Script text with indentation and the diagnostics lines."""

    def __init__(self, diagnostics: bool):
        self.lines = []
        self.depth = 0
        self.diagnostics = diagnostics

    def __call__(self, *lines):
        for line in lines:
            first = line.split(" ")[0]
            if first in ("endif", "loop", "end"):
                self.depth -= 1
            pad = "    " * (self.depth - (1 if first in ("elseif", "else") else 0))
            self.lines.append(pad + line if line else "")
            if first in ("if", "while", "foreach") or "begin function" in line:
                self.depth += 1

    def diag(self, message: str, *args):
        """Prints to the console and appends to the diagnostics log. `message` uses NVSE format specifiers."""
        if not self.diagnostics:
            return
        tail = (" " + " ".join(args)) if args else ""
        self(f'PrintC "NVRTX test cell: {message}"{tail}',
             f'WriteStringToFile "{DIAG_FILE}" 1 "{message}%r"{tail}')

    def text(self) -> str:
        return "\r\n".join(self.lines) + "\r\n"


def emit_crate_lookup(s: Script, containers, map_name: str, ref_name: str):
    """Fills the stringmap `map_name` with key -> crate ref for every crate that resolves (through `ref_name`)."""
    s(f'let {map_name} := ar_Construct "stringmap"')
    for c in containers:
        s(f'let {ref_name} := {mine(c["ref"])}', f"if eval IsFormValid {ref_name}",
          f'let {map_name}["{c["key"]}"] := {ref_name}', "endif")


def emit_fill(s: Script, layout):
    s("", "; ---- Item hall ---------------------------------------------------------------------------------------")
    s("let rFill := begin function {ref rActivated, ref rActivator}")
    s("int iWT", "int iNP", "int iScoped", "int iM", "int iEq", "int iK", "int iPlay", "int iFound", "int iAdded",
      "int iEmpty", "int iSize", "ref rW", "ref rC", "ref rMod", "ref rAmmo", "string_var sCat", "string_var sName",
      "array_var aCrateMap", "array_var aEmpty", "array_var aAdded", "array_var aForms", "array_var aE",
      "array_var aF")
    s.diag("activation of %i by %i", "rActivated", "rActivator")
    s("if eval rActivator != PlayerRef")
    s.diag("not the player: no fill")
    s("return", "endif")
    s("if rActivated.GetNumItems > 0")
    s.diag("%i already holds items: no fill", "rActivated")
    s("return", "endif")
    emit_crate_lookup(s, layout["containers"], "aCrateMap", "rC")
    s('let aEmpty := ar_Construct "stringmap"', 'let aAdded := ar_Construct "stringmap"', "let iEmpty := 0")
    s("foreach aE <- aCrateMap", 'let rC := aE["value"]', "if rC.GetNumItems == 0",
      'if eval aE["key"] != "ByPlugin"', 'let aEmpty[aE["key"]] := rC', 'let aAdded[aE["key"]] := 0',
      "let iEmpty += 1", "endif", "endif", "loop")
    s("let iSize := ar_Size aCrateMap")
    s.diag("fill start: %.0f crates resolve, %.0f empty", "iSize", "iEmpty")
    # Weapons.
    s(f"let aForms := GetLoadedTypeArray {TYPE_WEAP}", "let iFound := 0")
    s("foreach aE <- aForms", 'let rW := aE["value"]', "let sName := GetName rW",
      "if eval (IsPlayable rW) && (sv_Length sName) > 0", "let iFound += 1",
      "let iWT := GetWeaponType rW", "let iNP := GetWeaponNumProjectiles rW")
    cats = [("iWT == 0", "Unarmed"), ("iWT <= 2", "Melee"), ("iWT == 3", "Pistols"), ("iWT == 4", "EnergyPistols"),
            ("iWT == 5", "Rifles"), ("iWT == 6", "Automatic"), ("iWT == 7", "EnergyRifles"), ("iWT <= 9", "Heavy")]
    for i, (cond, cat) in enumerate(cats):
        s(f"{'if' if i == 0 else 'elseif'} {cond}", f'let sCat := "{cat}"')
    s("else", 'let sCat := "Explosives"', "endif")
    s("if eval (iNP > 1) && (iWT == 3 || iWT == 5 || iWT == 6)", 'let sCat := "Shotguns"', "endif")
    s("if eval ar_HasKey aEmpty sCat", "let rC := aEmpty[sCat]", "rC.AddItemAlt rW 1",
      "let aAdded[sCat] := aAdded[sCat] + 1", "endif")
    s("let iScoped := GetWeaponHasScope rW", "let iM := 1", "while iM <= 3",
      f"if eval (GetWeaponItemModEffect iM rW) == {SCOPE_EFFECT}", "let iScoped := 1", "endif", "let iM += 1", "loop")
    s('if eval iScoped && (ar_HasKey aEmpty "Scoped")', 'let rC := aEmpty["Scoped"]', "rC.AddItemAlt rW 1",
      'let aAdded["Scoped"] := aAdded["Scoped"] + 1', "let iM := 1", "while iM <= 3",
      "let rMod := GetWeaponItemMod iM rW", "if eval IsFormValid rMod", "rC.AddItemAlt rMod 1", "endif",
      "let iM += 1", "loop", "let rAmmo := GetWeaponAmmo rW", "if eval IsFormValid rAmmo", "rC.AddItemAlt rAmmo 500",
      "endif", "endif")
    s("endif", "sv_Destruct sName", "loop")
    s("let iSize := ar_Size aForms")
    s.diag("WEAP: %.0f loaded, %.0f playable and named", "iSize", "iFound")
    # Everything else.
    for code, label in OTHER_TYPES:
        s(f"let aForms := GetLoadedTypeArray {code}", "let iFound := 0")
        s("foreach aF <- aForms", 'let rW := aF["value"]', "let sName := GetName rW", "let iPlay := 0",
          "if eval (sv_Length sName) > 0", "let iPlay := 1")
        if code in (TYPE_ARMO, TYPE_AMMO):
            s("let iPlay := IsPlayable rW")
        s("endif", "if iPlay", "let iFound += 1")
        if code == TYPE_IMOD:
            s('let sCat := "WeaponMods"')
        elif code == TYPE_AMMO:
            s('let sCat := "Ammo"')
        elif code == TYPE_ARMO:
            s("let iEq := GetEquipType rW", "if iEq == 8", 'let sCat := "Headgear"', "else", 'let sCat := "Armor"',
              "endif")
        elif code == TYPE_ALCH:
            s("let iEq := GetEquipType rW", "if eval iEq == 12 || iEq == 13", 'let sCat := "Food"', "else",
              'let sCat := "Chems"', "endif")
        elif code == TYPE_MISC:
            s('let sCat := "Misc"')
        elif code in (TYPE_CHIP, TYPE_CCRD, TYPE_CMNY):
            s('let sCat := "Currency"')
        else:
            s('let sCat := "Papers"')
        s("if eval ar_HasKey aEmpty sCat", "let rC := aEmpty[sCat]", "rC.AddItemAlt rW 1",
          "let aAdded[sCat] := aAdded[sCat] + 1", "endif", "endif", "sv_Destruct sName", "loop")
        s("let iSize := ar_Size aForms")
        s.diag(f"{label}: %.0f loaded, %.0f used", "iSize", "iFound")
    s("foreach aE <- aAdded", 'let sCat := aE["key"]', 'let iAdded := aE["value"]')
    s.diag("%z: %.0f items added", "sCat", "iAdded")
    s("loop")
    s('MessageExAlt 3 "Test cell: crates filled from the loaded plugins."')
    s("end")
    # Registration.
    s("let iN := 0")
    emit_crate_lookup(s, layout["containers"], "aTopCrates", "rTop")
    s("foreach aEntry <- aTopCrates", 'let rCrate := aEntry["value"]', 'if eval aEntry["key"] != "ByPlugin"',
      'SetEventHandler "OnActivate" rFill "first"::rCrate', "let iN += 1", "endif", "loop")
    s("let iTopSize := ar_Size aTopCrates")
    s.diag(f"crate table: %.0f of {len(layout['containers'])} crates resolve, fill handler on %.0f", "iTopSize", "iN")
    for c in layout["containers"]:
        s(f'if eval !(ar_HasKey aTopCrates "{c["key"]}")')
        s.diag(f'crate {c["key"]} ({c["ref"]}) does not resolve')
        s("endif")


def emit_impact(s: Script, layout):
    units_per_m = layout["units_per_m"]
    s("", "; ---- Impact readout ----------------------------------------------------------------------------------")
    s("let rImpact := begin function {}")
    s("ref rProj", "ref rHit", "ref rWeap", "ref rT", "float fX", "float fY", "float fZ", "float fR", "float fU",
      "float fDist", "float fRcm", "float fUcm", "float fRmrad", "float fUmrad", "float fBar", "int iProj",
      "string_var sLabel", "array_var aT")
    s("let rProj := GetSelf", "if eval (rProj.GetProjectileRefSource) != PlayerRef", "return", "endif",
      "let rHit := rProj.GetProjectileRefImpactRef", "if eval !(IsFormValid rHit)", "return", "endif")
    # aT: [cx, cy, cz, rx, ry, rz, ux, uy, uz, distance (units), label, pass bar (mrad)] of the target hit.
    for t in layout["targets"]:
        c, r, u = t["center"], t["right"], t["up"]
        vals = [num(v) for v in c + r + u] + [num(t["distance_m"] * units_per_m), '"' + t["name"].upper() + '"',
                                              num(t["bar_mrad"])]
        s(f'let rT := {mine(t["ref"])}', "if eval rHit == rT", f"let aT := ar_List {', '.join(vals)}", "endif")
    s("if eval (ar_Size aT) < 12", "return", "endif")
    s("rProj.GetPosEx fX fY fZ", "let fR := (fX - aT[0]) * aT[3] + (fY - aT[1]) * aT[4] + (fZ - aT[2]) * aT[5]",
      "let fU := (fX - aT[0]) * aT[6] + (fY - aT[1]) * aT[7] + (fZ - aT[2]) * aT[8]", "let fDist := aT[9]",
      "let rWeap := rProj.GetProjectileRefWeapon", "let iProj := 1", "if eval IsFormValid rWeap",
      "let iProj := GetWeaponNumProjectiles rWeap", "endif", "let sLabel := aT[10]", "let fBar := aT[11]",
      f"let fRcm := fR * {num(100.0 / units_per_m)}", f"let fUcm := fU * {num(100.0 / units_per_m)}",
      "let fRmrad := fR / fDist * 1000", "let fUmrad := fU / fDist * 1000",
      'MessageExAlt 6 "%z  R %.1f cm  U %.1f cm  (%.2f / %.2f mrad)" sLabel fRcm fUcm fRmrad fUmrad',
      f'WriteStringToFile "{IMPACT_FILE}" 1 "%.3f %.3f %.3f %i %i %.0f %.2f%r" fX fY fZ rHit rWeap iProj fBar')
    s.diag("impact on %z at %.1f %.1f %.1f", "sLabel", "fX", "fY", "fZ")
    s("sv_Destruct sLabel", "end")
    s(f"let aEntry := GetLoadedTypeArray {TYPE_PROJ}", "let iN := 0", "foreach aE2 <- aEntry",
      'let rForm := aE2["value"]', "SetOnProjectileImpactEventHandler rImpact 1 rForm", "let iN += 1", "loop")
    s.diag("impact handler on %.0f projectiles", "iN")


def emit_picker(s: Script, bycrate: str):
    """The plugin picker's callback as a local lambda of the pad handler (rCallback): button 0..7 a plugin of the
    current page, 8 the next page, 9 cancel."""
    s("let rCallback := begin function {int iButton}", "int iPickPage", "int iPickCount", "int iIdx", "int iK", "int iT", "ref rPickCrate",
      "ref rPickItem", "string_var sName", "array_var aTypes", "array_var aForms", "array_var aE", "array_var aF")
    s.diag("plugin picker: button %.0f", "iButton")
    s('let iPickPage := AuxVarGetFlt "*NVRTXPickPage" 0 PlayerRef', "let iPickCount := GetNumLoadedMods",
      "if iButton == 9", "return", "elseif iButton == 8", "let iPickPage += 1", "if iPickPage * 8 >= iPickCount",
      "let iPickPage := 0", "endif", 'AuxVarSetFlt "*NVRTXPickPage" iPickPage 0 PlayerRef',
      'MessageExAlt 3 "Test cell: next page. Activate CHOOSE PLUGIN again."', "return", "endif",
      "let iIdx := iPickPage * 8 + iButton", "if iIdx >= iPickCount", "return", "endif",
      "let sName := GetNthModName iIdx", "let iIdx := GetModIndex $sName", f"let rPickCrate := {mine(bycrate)}",
      "rPickCrate.RemoveAllItems",
      "let aTypes := ar_List " + ", ".join(str(c) for c in [TYPE_WEAP] + [c for c, _ in OTHER_TYPES]),
      "let iK := 0", "foreach aE <- aTypes", 'let iT := aE["value"]', "let aForms := GetLoadedTypeArray iT iIdx",
      "foreach aF <- aForms", 'let rPickItem := aF["value"]', "if eval (sv_Length (GetName rPickItem)) > 0",
      "rPickCrate.AddItemAlt rPickItem 1", "let iK += 1", "endif", "loop", "loop")
    s.diag("plugin %z: %.0f items", "sName", "iK")
    s('MessageExAlt 4 "Test cell: the BY PLUGIN crate holds the items of %z." sName', "sv_Destruct sName", "end")


def emit_pads(s: Script, layout, vanilla_forms):
    markers = layout["markers"]
    lights = {lt["key"]: lt["ref"] for lt in layout["lights"]}
    bycrate = next(c["ref"] for c in layout["containers"] if c["key"] == "ByPlugin")
    s("", "; ---- Pads ----------------------------------------------------------------------------------------------")
    # Precision mode comes back when another weapon is equipped.
    s("let rEquip := begin function {ref rActor, ref rItem}", "ref rHeld",
      'if eval (AuxVarGetFlt "*NVRTXPrecision" 0 PlayerRef) == 0', "return", "endif",
      'let rHeld := AuxVarGetRef "*NVRTXPrecisionWeap" 0 PlayerRef', "if eval rItem != rHeld",
      'SetWeaponSpread (AuxVarGetFlt "*NVRTXPrecisionSpread" 0 PlayerRef) rHeld',
      'SetWeaponMinSpread (AuxVarGetFlt "*NVRTXPrecisionMinSpread" 0 PlayerRef) rHeld',
      'AuxVarSetFlt "*NVRTXPrecision" 0 0 PlayerRef',
      'MessageExAlt 3 "Test cell: precision mode off (weapon changed)."', "endif", "end",
      'SetEventHandler "OnActorEquip" rEquip "first"::PlayerRef')

    s("let rHandler := begin function {ref rActivated, ref rActivator}", "string_var sAction",
      "string_var sButtons", "ref rW", "ref rT", "ref rLight", "ref rCallback", "int iPage", "int iCount", "int iI",
      "if eval rActivator != PlayerRef", "return", "endif")
    for p in layout["pads"]:
        s(f'let rT := {mine(p["ref"])}', "if eval rActivated == rT", f'let sAction := "{p["action"]}"')
        if p["action"].startswith("light:"):
            s(f'let rLight := {mine(lights[p["action"].split(":", 1)[1]])}')
        s("endif")
    s.diag("pad %i: %z", "rActivated", "sAction")
    s("if eval (sv_Length sAction) == 0", "return", "endif", "let rW := PlayerRef.GetEquippedObject 5")
    s('if eval sAction == "to_yard"', f"let rT := {mine(markers['Yard']['ref'])}", "PlayerRef.MoveTo rT",
      'elseif eval sAction == "to_range" || sAction == "to_bench"', f"let rT := {mine(markers['Bench']['ref'])}",
      "PlayerRef.MoveTo rT", 'elseif eval sAction == "to_compass"',
      f"let rT := {mine(markers['CompassBench']['ref'])}", "PlayerRef.MoveTo rT",
      'elseif eval sAction == "precision"', 'if eval (AuxVarGetFlt "*NVRTXPrecision" 0 PlayerRef) != 0',
      'let rT := AuxVarGetRef "*NVRTXPrecisionWeap" 0 PlayerRef',
      'SetWeaponSpread (AuxVarGetFlt "*NVRTXPrecisionSpread" 0 PlayerRef) rT',
      'SetWeaponMinSpread (AuxVarGetFlt "*NVRTXPrecisionMinSpread" 0 PlayerRef) rT',
      'AuxVarSetFlt "*NVRTXPrecision" 0 0 PlayerRef', 'MessageExAlt 3 "Test cell: precision mode off."',
      "elseif eval IsFormValid rW", 'AuxVarSetRef "*NVRTXPrecisionWeap" rW 0 PlayerRef',
      'AuxVarSetFlt "*NVRTXPrecisionSpread" (GetWeaponSpread rW) 0 PlayerRef',
      'AuxVarSetFlt "*NVRTXPrecisionMinSpread" (GetWeaponMinSpread rW) 0 PlayerRef', "SetWeaponSpread 0 rW",
      "SetWeaponMinSpread 0 rW", "PlayerRef.SetEquippedCurrentHealth (GetHealth rW) 5",
      'AuxVarSetFlt "*NVRTXPrecision" 1 0 PlayerRef',
      'MessageExAlt 3 "Test cell: precision mode on (no spread, full condition)."', "endif",
      'elseif eval sAction == "reset_log"', f'WriteStringToFile "{IMPACT_FILE}" 0 ""',
      'MessageExAlt 3 "Test cell: impact log cleared."', 'elseif eval sAction == "ammo"', "if eval IsFormValid rW",
      "let rT := GetWeaponAmmo rW", "if eval IsFormValid rT", "PlayerRef.AddItemAlt rT 500", "endif", "endif",
      'elseif eval sAction == "mods_on"', "PlayerRef.SetEquippedWeaponModFlags 7",
      'elseif eval sAction == "mods_off"', "PlayerRef.SetEquippedWeaponModFlags 0",
      'elseif eval sAction == "pick_plugin"')
    emit_picker(s, bycrate)
    s('let iPage := AuxVarGetFlt "*NVRTXPickPage" 0 PlayerRef',
      "let iCount := GetNumLoadedMods", 'let sButtons := "Fill the BY PLUGIN crate with the items of:"',
      "let iI := 0", "while iI < 8", "if iPage * 8 + iI < iCount",
      'let sButtons := sButtons + "|" + (GetNthModName (iPage * 8 + iI))', "else", 'let sButtons := sButtons + "|-"',
      "endif", "let iI += 1", "loop", 'let sButtons := sButtons + "|Next page|Cancel"',
      'MessageBoxExAlt rCallback "%z" sButtons', "sv_Destruct sButtons",
      'elseif eval sAction == "noon"', "set GameHour to 12", 'elseif eval sAction == "sunset"',
      "set GameHour to 19", 'elseif eval sAction == "midnight"', "set GameHour to 0",
      'elseif eval sAction == "clear"', f"let rT := {vanilla(vanilla_forms['WeatherClear'][0])}", "ForceWeather rT 1",
      'elseif eval sAction == "freeze"', 'if eval (AuxVarGetFlt "*NVRTXFrozen" 0 PlayerRef) != 0',
      'let TimeScale := AuxVarGetFlt "*NVRTXTimeScale" 0 PlayerRef', 'AuxVarSetFlt "*NVRTXFrozen" 0 0 PlayerRef',
      'MessageExAlt 3 "Test cell: time runs."', "else", 'AuxVarSetFlt "*NVRTXTimeScale" TimeScale 0 PlayerRef',
      "set TimeScale to 0", 'AuxVarSetFlt "*NVRTXFrozen" 1 0 PlayerRef', 'MessageExAlt 3 "Test cell: time frozen."',
      "endif", 'elseif eval (sv_Find "light:" sAction) == 0', "if eval IsFormValid rLight",
      "if rLight.GetDisabled", "rLight.Enable", "else", "rLight.Disable", "endif", "endif", "endif",
      "sv_Destruct sAction", "end")
    s("let iN := 0")
    for p in layout["pads"]:
        s(f'let rPad := {mine(p["ref"])}', "if eval IsFormValid rPad", 'SetEventHandler "OnActivate" rHandler "first"::rPad',
          "let iN += 1", "else")
        s.diag(f'pad {p["key"]} ({p["ref"]}) does not resolve')
        s("endif")
    s.diag(f"pad handler on %.0f of {len(layout['pads'])} pads", "iN")


def script_text(layout: dict, vanilla_forms: dict, diagnostics: bool = True) -> str:
    s = Script(diagnostics)
    s("; New Vegas RTX developer test cell. Generated by tools/test_cell/build.py: edit the generator, not this file.",
      f"; Needs xNVSE 6 and JIP LN. Does nothing unless {PLUGIN} is loaded.", "")
    s("int iN", "ref rForm", "ref rCrate", "ref rPad", "ref rFill", "ref rImpact", "ref rEquip",
      "ref rHandler", "ref rTop", "int iV", "int iJ", "int iL", "int iTopSize", "array_var aTopCrates",
      "array_var aEntry", "array_var aE2", "")
    s("let iV := GetNVSEVersion", 'let iJ := GetPluginVersion "JIP NVSE Plugin"', f'let iL := IsModLoaded "{PLUGIN}"')
    s.diag("script start: xNVSE %.0f, JIP %.0f, plugin loaded %.0f", "iV", "iJ", "iL")
    s("if GetNVSEVersion < 6")
    s.diag("stop: xNVSE older than 6")
    s("return", "endif", 'if IsPluginInstalled "JIP NVSE Plugin" == 0')
    s.diag("stop: JIP LN not loaded")
    s("return", "endif", f'if IsModLoaded "{PLUGIN}" == 0')
    s.diag(f"stop: {PLUGIN} not loaded")
    s("return", "endif")
    emit_fill(s, layout)
    emit_impact(s, layout)
    emit_pads(s, layout, vanilla_forms)
    s.diag("script end: handlers registered")
    return s.text()


def write(ctx, diagnostics: bool = True):
    from build import write_file
    text = script_text(ctx.layout, ctx.vanilla, diagnostics)
    write_file(os.path.join(ctx.out, SCRIPT_PATH), text.encode("cp1252"))
    # An empty impact log, so the folder exists for the script's writes and the wrapper's reads.
    write_file(os.path.join(ctx.out, "Config", "NewVegasRTX", "AimCheck", "impacts.txt"), b"")
