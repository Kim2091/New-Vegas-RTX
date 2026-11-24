"""Writes the test cell's Remix mod: Root/rtx-remix/mods/NVRTXTestCell/mod.usda and one ownership file per material
in Root/rtx-remix/mods/owners (docs/packaging-remix-mods.md).

Each material in the layout's "materials" list becomes one `over "mat_<HASH>"` under /RootNode/Looks, keyed by the
hash of the texture that patch alone uses. Values are constants, so they are exact:

    diffuse   AperturePBR_Opacity, the patch's linear albedo, roughness 1, metallic 0
    rough     AperturePBR_Opacity, gray albedo, the ladder's roughness, metallic 0
    metal     AperturePBR_Opacity, the albedo, roughness and metallic given
    glass     AperturePBR_Translucent, the transmittance color and IOR given
    emissive  AperturePBR_Opacity, black albedo, emission on with intensity base x 2^stop
"""

import os

MOD_NAME = "NVRTXTestCell"


def _color(rgb) -> str:
    return "(" + ", ".join(f"{c:.6g}" for c in rgb) + ")"


def _shader(mdl: str, inputs: list) -> str:
    lines = ['            uniform token info:implementationSource = "sourceAsset"',
             f'            uniform asset info:mdl:sourceAsset = @{mdl}.mdl@',
             f'            uniform token info:mdl:sourceAsset:subIdentifier = "{mdl}"']
    lines += ["            " + i for i in inputs]
    return "\n".join(lines)


def material_inputs(mat: dict):
    kind = mat["kind"]
    if kind == "diffuse":
        return "AperturePBR_Opacity", [f"color3f inputs:diffuse_color_constant = {_color(mat['linear'])}",
                                       "float inputs:reflection_roughness_constant = 1",
                                       "float inputs:metallic_constant = 0"]
    if kind in ("rough", "metal"):
        return "AperturePBR_Opacity", [f"color3f inputs:diffuse_color_constant = {_color(mat['albedo'])}",
                                       f"float inputs:reflection_roughness_constant = {mat['roughness']:.6g}",
                                       f"float inputs:metallic_constant = {mat['metallic']:.6g}"]
    if kind == "glass":
        return "AperturePBR_Translucent", [f"color3f inputs:transmittance_color = {_color(mat['transmittance'])}",
                                           f"float inputs:ior_constant = {mat['ior']:.6g}",
                                           "bool inputs:thin_walled = 0"]
    if kind == "emissive":
        return "AperturePBR_Opacity", ["color3f inputs:diffuse_color_constant = (0, 0, 0)",
                                       "float inputs:reflection_roughness_constant = 1",
                                       "float inputs:metallic_constant = 0",
                                       "bool inputs:enable_emission = 1",
                                       f"color3f inputs:emissive_color_constant = {_color(mat['color'])}",
                                       f"float inputs:emissive_intensity = {mat['emissive_intensity']:.9g}"]
    raise ValueError(f"unknown material kind {kind}")


def mod_usda(materials: list) -> str:
    out = ["#usda 1.0", "(", '    upAxis = "Z"', ")", "", 'over "RootNode"', "{", '    over "Looks"', "    {"]
    seen = set()
    for mat in materials:
        name = "mat_" + mat["hash"]
        if name in seen:
            raise ValueError(f"two materials share {name}")
        seen.add(name)
        mdl, inputs = material_inputs(mat)
        out += [f'        over "{name}"  # {mat["name"]}', "        {", '            over "Shader"', "            {"]
        out += ["    " + line for line in _shader(mdl, inputs).split("\n")]
        out += ["            }", "        }", ""]
    if out[-1] == "":
        out.pop()
    out += ["    }", "}", ""]
    return "\n".join(out)


def write(ctx):
    from build import write_file
    mats = ctx.layout["materials"]
    root = os.path.join(ctx.out, "Root", "rtx-remix", "mods")
    write_file(os.path.join(root, MOD_NAME, "mod.usda"), mod_usda(mats).encode())
    for mat in mats:
        write_file(os.path.join(root, "owners", "mat_" + mat["hash"]), (MOD_NAME + "\n").encode())
