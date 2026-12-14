// Parts of the Remix API that New Vegas RTX uses and that the Remix Plus header in remix/remix_c.h does not have yet.
//
// Each block goes away by itself once remix_c.h defines the same thing (the #ifndef at its top), so the header can be
// replaced with a newer one without touching this file. Every use asks the runtime first (api::struct_revision), so a
// runtime that lacks a part never receives it. The numbers are the ones the Remix Plus side chose for these parts
// (deploy/plans/fnv-on-dev-20261213/PLAN.md, "Runtime agent"); remove a block here once the header has it.
#pragma once

#include <remix/remix_c.h>

// SetupCamera: this camera counts only for a frame whose draws give the runtime no main camera of their own. Supported
// when the runtime reports revision 2 or later of remixapi_CameraInfoFrameEventsEXT. An older runtime
// would take the camera as a real one.
#ifndef REMIXAPI_CAMERA_FRAME_EVENT_FALLBACK
#define REMIXAPI_CAMERA_FRAME_EVENT_FALLBACK 0x10u
#endif

// A material of up to 8 blended layers, with RGB tangent-space normal maps. Chained behind remixapi_MaterialInfoOpaqueEXT.
#ifndef REMIXAPI_TERRAIN_MAX_LAYERS
#define REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TERRAIN_LAYERS_EXT static_cast<remixapi_StructType>(0x4E560106)
#define REMIXAPI_TERRAIN_MAX_LAYERS 8

// Multi-layer terrain blended per hit in the opaque material shader. Valid only if remixapi_MaterialInfo
// contains remixapi_MaterialInfoOpaqueEXT in its pNext chain (MaterialInfo -> OpaqueEXT -> TerrainLayersEXT).
// Per hit, with uv = the mesh texcoord and weightUV = uv * weightUvScale + weightUvOffset:
//   w0123 = weightTextures[0](weightUV), w4567 = weightTextures[1](weightUV)   (bilinear, clamp to edge)
//   albedo = sum_i w_i * albedoTextures[i](uv)                                (not renormalised)
//   albedo *= tintTexture(weightUV).rgb                                        (if present)
//   albedo = max(albedo, 0)            (layers and tint may be float textures, see TextureInfoHostImportEXT.vkFormat)
//   normal = normalize(sum_i w_i * decode(normalTextures[i](uv)))             (missing normal layer = (0,0,1))
// Roughness/metallic come from the OpaqueEXT constants. Set MaterialInfo.albedoTexture to layer 0 as a fallback.
// Parallax (POM), when any heightTextures[i] is set and OpaqueEXT.displaceIn/displaceOut > 0: the march runs on the
//   blended height field depth(uv) = sum_i w_i * (1 - heightTextures[i](uv).r) / sum_i w_i, with the weights read once
//   at the undisplaced weightUV (a layer without a height map counts as flat, i.e. white = the surface itself).
//   Depth comes from OpaqueEXT.displaceIn/displaceOut; always the raymarch POM (QuadtreePOM needs one texture).
// Textures: "0x%016llX" of a remixapi_TextureInfo.hash passed to CreateTexture, or file paths; NULL/"" = none.
typedef struct remixapi_MaterialInfoTerrainLayersEXT {
  remixapi_StructType sType;
  void*               pNext;
  uint32_t            layerCount;                                   // 1..REMIXAPI_TERRAIN_MAX_LAYERS
  remixapi_Path       albedoTextures[REMIXAPI_TERRAIN_MAX_LAYERS];
  remixapi_Path       normalTextures[REMIXAPI_TERRAIN_MAX_LAYERS];
  remixapi_Path       weightTextures[2];                            // RGBA UNORM: [0] = layers 0-3, [1] = layers 4-7
  remixapi_Path       tintTexture;                                  // optional RGB multiplier (UNORM)
  remixapi_Float2D    weightUvScale;
  remixapi_Float2D    weightUvOffset;
  remixapi_Bool       normalsRgbTangentSpace;                       // 1: RGB 0.5-biased DirectX tangent space, 0: octahedral
  // Optional per-layer height maps (terrain POM), R channel, white = top. NULL/"" = flat layer.
  // Client, bridge and runtime must be built from the same header (the bridge serialises every field).
  remixapi_Path       heightTextures[REMIXAPI_TERRAIN_MAX_LAYERS];
} remixapi_MaterialInfoTerrainLayersEXT;
#endif

// A scope, sight or binocular lens, chained on remixapi_CameraInfo. Lengths in world units, positions and directions in
// world space. Needs rtx.lens.enable.
#ifndef REMIXAPI_CAMERA_LENS_KIND_TELESCOPIC
#define REMIXAPI_STRUCT_TYPE_CAMERA_INFO_LENS_EXT static_cast<remixapi_StructType>(0x4E560107)
#define REMIXAPI_INSTANCE_CATEGORY_BIT_HIGHLIGHT_HOSTILE (1 << 28)
#define REMIXAPI_INSTANCE_CATEGORY_BIT_HEAT_SOURCE       (1 << 29)
#define REMIXAPI_CAMERA_LENS_RETICLE_NONE      0u
#define REMIXAPI_CAMERA_LENS_RETICLE_CROSSHAIR 1u
#define REMIXAPI_CAMERA_LENS_RETICLE_DUPLEX    2u
#define REMIXAPI_CAMERA_LENS_RETICLE_DOT       3u
#define REMIXAPI_CAMERA_LENS_RETICLE_CIRCLE_DOT 4u
#define REMIXAPI_CAMERA_LENS_RETICLE_MIL_DOT   5u
#define REMIXAPI_CAMERA_LENS_RETICLE_GERMAN    6u
#define REMIXAPI_CAMERA_LENS_RETICLE_DROP      7u
#define REMIXAPI_CAMERA_LENS_RETICLE_STADIA    8u
#define REMIXAPI_CAMERA_LENS_RETICLE_FRAME     9u
#define REMIXAPI_CAMERA_LENS_RETICLE_GRID      10u
#define REMIXAPI_CAMERA_LENS_RETICLE_DIAL      11u
#define REMIXAPI_CAMERA_LENS_RETICLE_TEXTURE   12u
#define REMIXAPI_CAMERA_LENS_KIND_TELESCOPIC   0u
#define REMIXAPI_CAMERA_LENS_KIND_REFLEX       1u
#define REMIXAPI_CAMERA_LENS_APERTURE_CIRCLE   0u
#define REMIXAPI_CAMERA_LENS_APERTURE_RECTANGLE 1u
// BINOCULAR: the union of two circles of radius eyepieceRadius whose centers sit apertureAspect * eyepieceRadius to
// the left and right of the axis (below 1 they overlap). One magnified image, centered on the axis, fills both.
#define REMIXAPI_CAMERA_LENS_APERTURE_BINOCULAR 2u
#define REMIXAPI_CAMERA_LENS_VISION_NONE       0u
#define REMIXAPI_CAMERA_LENS_VISION_NIGHT      1u
#define REMIXAPI_CAMERA_LENS_VISION_THERMAL    2u
#define REMIXAPI_CAMERA_LENS_FLAG_HIGHLIGHT_HOSTILES 0x1u
// While a lens with this flag is active, everything outside every lens is black, as behind a binocular or scope
// mask, and the lens windows get a soft edge that fades into it. The HUD drawn after the frame stays visible.
#define REMIXAPI_CAMERA_LENS_FLAG_OCCLUDE_OUTSIDE   0x2u
// The reticle is in the first focal plane: it grows with the magnification, by magnification over the reference
// magnification (referenceMagnification, else minMagnification). Without either, it keeps its size. The rangefinder
// readout keeps its size.
#define REMIXAPI_CAMERA_LENS_FLAG_FIRST_FOCAL_PLANE 0x4u
// The lens' vision mode draws no grain. Everything else about the mode stays.
#define REMIXAPI_CAMERA_LENS_FLAG_NO_GRAIN          0x8u
// TEXTURE: the reticle is the image at reticleTexture, a file path the runtime loads in the background and keeps,
// or "0x<16 hex digits>" for a texture made with remixapi_CreateTexture. The image covers the square from -1 to 1 of
// reticle space (the field stop's radius is 1), or from -apertureAspect to apertureAspect across for a rectangle.
// Its alpha is the ink, drawn like the other reticles in reticleColor (unlit) or emitted (lit). Its color is not used.
// Nothing is drawn until the image is loaded.
#define REMIXAPI_CAMERA_LENS_MARKING_LABELS      0x1u
#define REMIXAPI_CAMERA_LENS_MARKING_RANGEFINDER 0x2u
typedef struct remixapi_CameraInfoLensEXT {
  remixapi_StructType sType;            // REMIXAPI_STRUCT_TYPE_CAMERA_INFO_LENS_EXT
  void*               pNext;
  uint64_t            id;               // nonzero, the same for the same lens across frames
  remixapi_Float3D    eyepieceCenter;
  remixapi_Float3D    axis;             // the optical axis, from the eye toward the objective
  remixapi_Float3D    up;               // the reticle's up direction, need not be perpendicular to the axis
  float               eyepieceRadius;
  float               objectiveDistance; // from the eyepiece to the objective along the axis
  float               objectiveRadius;
  float               magnification;
  float               fieldStopDegrees; // the apparent field stop half-angle
  float               eyeRelief;        // the ideal eye distance behind the eyepiece
  remixapi_Float3D    tint;             // the transmission tint of the glass
  uint32_t            reticle;          // REMIXAPI_CAMERA_LENS_RETICLE_*
  remixapi_Float3D    reticleColor;     // emitted when reticleRadiance is above 0, else ink transmittance
  float               reticleRadiance;  // 0 draws a black reticle
  float               reticleLineWidth; // the half-width of a line, as a fraction of the field stop radius
  uint32_t            kind;             // REMIXAPI_CAMERA_LENS_KIND_*
  uint32_t            aperture;         // REMIXAPI_CAMERA_LENS_APERTURE_*
  float               apertureAspect;   // the rectangle's width over its height, or a binocular circle's offset in radii
  uint32_t            visionMode;       // REMIXAPI_CAMERA_LENS_VISION_*
  uint32_t            lensFlags;        // REMIXAPI_CAMERA_LENS_FLAG_*
  float               minMagnification; // the host's zoom range, 0 for a fixed zoom
  remixapi_Float3D    reticleAccentColor;    // mil-dot dots and center dots
  float               reticleAccentRadiance; // 0 draws the accent as unlit ink
  remixapi_Float3D    edgeGlowColor;         // the glow ring at the field stop
  float               edgeGlowStrength;      // 0 for no ring
  float               edgeShade;             // 0..1, the darkening toward the field stop
  remixapi_Float3D    edgeTint;              // multiplied in toward the field stop, zero for none
  remixapi_Float3D    nightTint;             // the night vision phosphor color, zero for the runtime's
  float               nightGain;             // a multiplier on the metered night vision gain, 0 for 1
  uint32_t            markings;              // REMIXAPI_CAMERA_LENS_MARKING_*
  float               referenceMagnification; // the magnification a first focal plane reticle has its size at
  remixapi_Path       reticleTexture;        // REMIXAPI_CAMERA_LENS_RETICLE_TEXTURE's image, null for none
  remixapi_Float3D    markingColor;          // the labels' and rangefinder's color, zero for the accent's
  float               markingRadiance;       // 0 follows the accent (lit or ink), above 0 a displayed radiance
  float               markingOpacity;        // 0..1, the markings' coverage multiplier, 0 for 1
  float               parallaxDistance;      // world units at which the reticle has no parallax, 0 for none
  float               glareStrength;         // 0..1, veiling glare and a faint flare from bright light, 0 for none
  float               dirtStrength;          // 0..1, dirt and smudges on the glass, lit mainly by glare, 0 for none
} remixapi_CameraInfoLensEXT;
#endif
