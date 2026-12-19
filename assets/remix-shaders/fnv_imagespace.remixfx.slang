//! remixfx effect.id      = fnv_imagespace
//! remixfx effect.name    = New Vegas Screen Effects
//! remixfx effect.domain  = display
//! remixfx effect.enabled = true
//! remixfx param.strength = float 1 [0..1] step 0.01
//! remixfx param.strength.label = Strength
//! remixfx param.strength.tooltip = How much of the game's screen effects is applied. 0 leaves the picture alone.
//! remixfx param.category = From the game (New Vegas RTX sets these)
//! remixfx param.cinematic = float4 1 1 1 0.5 [0..8] step 0.01
//! remixfx param.cinematic.label = Saturation, brightness, contrast, contrast centre
//! remixfx param.cinematic.gameValue = __fnv.is.cinematic
//! remixfx param.cinematic.tooltip = The game's colour adjustment: saturation, brightness and contrast (1 = unchanged) and the brightness the contrast turns around.
//! remixfx param.tint = color4 1 1 1 0
//! remixfx param.tint.label = Tint
//! remixfx param.tint.gameValue = __fnv.is.tint
//! remixfx param.tint.tooltip = Tint colour and amount: the picture is pulled toward its brightness in this colour (night-vision scopes, chems, injuries).
//! remixfx param.fade = color4 0 0 0 0
//! remixfx param.fade.label = Fade
//! remixfx param.fade.gameValue = __fnv.is.fade
//! remixfx param.fade.tooltip = Fade colour and amount (fades to black or white, flashes).
//! remixfx param.blur = float 0 [0..16] step 0.05
//! remixfx param.blur.label = Blur
//! remixfx param.blur.gameValue = __fnv.is.blur
//! remixfx param.blur.tooltip = Whole-screen blur in the game's units (being hit hard, some chems).
//! remixfx param.doubleVision = float2 0 0 [0..1] step 0.001
//! remixfx param.doubleVision.label = Double vision
//! remixfx param.doubleVision.gameValue = __fnv.is.doubleVision
//! remixfx param.doubleVision.tooltip = How far the two copies of the picture drift apart (a share of the screen), and how much the edges blur.
//! remixfx param.radial = float4 0 0 0 0 [0..64] step 0.01
//! remixfx param.radial.label = Radial blur
//! remixfx param.radial.gameValue = __fnv.is.radialBlur
//! remixfx param.radial.tooltip = Blur toward a point (explosions, chems): strength, how fast it grows with distance from the point, where it starts, how fast it falls off again.
//! remixfx param.radialCentre = float3 0 0.5 0.5 [-8..8] step 0.01
//! remixfx param.radialCentre.label = Radial blur fall-off start and centre
//! remixfx param.radialCentre.gameValue = __fnv.is.radialBlurCentre
//! remixfx param.radialCentre.tooltip = Distance at which the radial blur starts to fall off again, and the point it blurs toward (0..1 across the screen).
//! remixfx param.bloom = float2 0 4 [0..16] step 0.01
//! remixfx param.bloom.label = Glow amount and size
//! remixfx param.bloom.gameValue = __fnv.is.bloom
//! remixfx param.bloom.tooltip = Glow around bright parts of the picture, as the game's own glow: amount (0 = off) and size. Off unless the New Vegas RTX settings turn it on.
//! remixfx param.category = Tuning
//! remixfx param.blurScale = float 1 [0..8] step 0.05
//! remixfx param.blurScale.label = Blur size
//! remixfx param.blurScale.tooltip = Pixels of blur (at 1080p) per unit of the game's blur.
//! remixfx param.bloomThreshold = float 0.55 [0..1] step 0.01
//! remixfx param.bloomThreshold.label = Glow threshold
//! remixfx param.bloomThreshold.tooltip = Brightness above which a part of the picture glows.

// The blurs work on a half-size copy of the picture, the glow on a quarter
// size copy. Each pass ends at once while nothing needs it, so with every
// game value at rest the effect is one full-screen pass.
//! remixfx texture.half   = rgba16f div 2
//! remixfx texture.halfH  = rgba16f div 2
//! remixfx texture.halfHV = rgba16f div 2
//! remixfx texture.glow   = rgba16f div 4
//! remixfx texture.glowH  = rgba16f div 4
//! remixfx pass.down    = entry downMain    over half   write half
//! remixfx pass.blurH   = entry blurHMain   over halfH  read half   write halfH
//! remixfx pass.blurV   = entry blurVMain   over halfHV read halfH  write halfHV
//! remixfx pass.glowIn  = entry glowInMain  over glow   read half   write glow
//! remixfx pass.glowH   = entry glowHMain   over glowH  read glow   write glowH
//! remixfx pass.glowV   = entry glowVMain   over glow   read glowH  write glow
//! remixfx pass.main    = entry main        over output read halfHV read glow write output

// New Vegas's image-space effects (its ImageSpace and ImageSpace modifier
// records) remade on the path-traced picture. New Vegas RTX reads the values
// the game computes for its own screen shaders every frame and sets the
// __fnv.is.* game values; while a value is set it replaces the parameter
// here (Remix Plus docs/RemixFx.md, "Binding a parameter to a game value").
// Without the plugin the defaults leave the picture unchanged.
//
// The math follows the game's shaders (the HDR blend with its colour
// adjustment, the whole-screen blur, the double vision, the radial blur and
// the glow's bright pass), which work on gamma-encoded values: the effect
// encodes to sRGB, applies them and decodes again. The colour steps run in the
// game's order: saturation, tint, brightness and contrast, fade. The game
// blurs after its colour steps; both are linear per pixel, so the order of
// the two does not change the result.

// ---- Bindings (the RemixFX ABI, declared here so the file stands alone) ----

struct RemixFxArgs {
  uint2 imageSize;
  float2 invImageSize;
  uint2 dispatchSize;
  float timeSeconds;
  uint frameIndex;
  uint passIndex;
  uint padding;
};

struct RemixFxParameters {
  float4 values[256];
  uint valueCount;
};

layout(binding = 0) Sampler2D<float4> InputColor;
layout(binding = 1) RWTexture2D<float4> OutputColor;
[[vk::binding(14)]] SamplerState RemixFxSceneLinearSampler;
[[vk::binding(18)]] ConstantBuffer<RemixFxParameters> remixFxParams;
layout(push_constant) ConstantBuffer<RemixFxArgs> cb;

#define REMIXFX_READ(n)  [[vk::binding(32 + (n))]]
#define REMIXFX_WRITE(n) [[vk::binding(48 + (n))]]

REMIXFX_WRITE(REMIXFX_TEX_half)   RWTexture2D<float4> HalfOut;
REMIXFX_READ(REMIXFX_TEX_half)    Texture2D<float4>   Half;
REMIXFX_WRITE(REMIXFX_TEX_halfH)  RWTexture2D<float4> HalfHOut;
REMIXFX_READ(REMIXFX_TEX_halfH)   Texture2D<float4>   HalfH;
REMIXFX_WRITE(REMIXFX_TEX_halfHV) RWTexture2D<float4> HalfHVOut;
REMIXFX_READ(REMIXFX_TEX_halfHV)  Texture2D<float4>   HalfHV;
REMIXFX_WRITE(REMIXFX_TEX_glow)   RWTexture2D<float4> GlowOut;
REMIXFX_READ(REMIXFX_TEX_glow)    Texture2D<float4>   Glow;
REMIXFX_WRITE(REMIXFX_TEX_glowH)  RWTexture2D<float4> GlowHOut;
REMIXFX_READ(REMIXFX_TEX_glowH)   Texture2D<float4>   GlowH;

float param(uint i) { return remixFxParams.values[i >> 2u][i & 3u]; }
float2 param2(uint i) { return float2(param(i), param(i + 1u)); }
float3 param3(uint i) { return float3(param(i), param(i + 1u), param(i + 2u)); }
float4 param4(uint i) { return float4(param(i), param(i + 1u), param(i + 2u), param(i + 3u)); }

// Component offsets, in declaration order.
static const uint kStrength       = 0u;
static const uint kCinematic      = 1u;   // saturation, brightness, contrast, pivot
static const uint kTint           = 5u;   // r g b amount
static const uint kFade           = 9u;   // r g b amount
static const uint kBlur           = 13u;
static const uint kDoubleVision   = 14u;  // offset, edge blur
static const uint kRadial         = 16u;  // strength, ramp up, start, ramp down
static const uint kRadialCentre   = 20u;  // down start, centre x, centre y
static const uint kBloom          = 23u;  // amount, size
static const uint kBlurScale      = 25u;
static const uint kBloomThreshold = 26u;

static const float3 kLuma = float3(0.299f, 0.587f, 0.114f);  // the game's shaders' weights

// ---- Helpers ----

float3 toGamma(float3 c) {
  c = max(c, 0.0f);
  return select(c <= 0.0031308f, c * 12.92f, 1.055f * pow(c, 1.0f / 2.4f) - 0.055f);
}

float3 toLinear(float3 c) {
  c = max(c, 0.0f);
  return select(c <= 0.04045f, c / 12.92f, pow((c + 0.055f) / 1.055f, 2.4f));
}

float strength() { return saturate(param(kStrength)); }

// The whole-screen blur's Gaussian sigma in half-size texels. The double
// vision's edges use the game's 5-tap blur, about one full-size texel.
float blurSigmaHalf() {
  const float s = strength();
  const float scale = float(cb.imageSize.y) / 1080.0f * max(param(kBlurScale), 0.0f);
  float sigma = max(param(kBlur), 0.0f) * scale * s;
  if (param(kDoubleVision + 1u) * s > 0.0f) {
    sigma = max(sigma, 2.0f * scale);
  }
  return sigma * 0.5f;
}

bool blurNeeded() { return blurSigmaHalf() > 0.05f; }

float bloomAmount() { return max(param(kBloom), 0.0f) * strength(); }

// The glow's sigma in quarter-size texels: the game's size (its HDR blur
// radius, 1..7) a few texels each, scaled to 1080p.
float glowSigmaQuarter() {
  return max(param(kBloom + 1u), 0.5f) * 1.5f * float(cb.imageSize.y) / 1080.0f;
}

float2 passUv(uint2 pixel) {
  return (float2(pixel) + 0.5f) / float2(max(cb.dispatchSize, uint2(1u, 1u)));
}

// A separable Gaussian along `dir` (in texels of `size`), up to 48 taps a side,
// using bilinear pairs.
float4 gaussian(Texture2D<float4> src, float2 uv, float2 dir, float2 size, float sigma) {
  const float radius = min(ceil(sigma * 3.0f), 48.0f);
  float4 sum = src.SampleLevel(RemixFxSceneLinearSampler, uv, 0.0f);
  float total = 1.0f;
  const float k = -0.5f / max(sigma * sigma, 1e-4f);
  for (float i = 1.0f; i <= radius; i += 2.0f) {
    const float w0 = exp(k * i * i);
    const float w1 = exp(k * (i + 1.0f) * (i + 1.0f));
    const float w = w0 + w1;
    const float o = i + w1 / max(w, 1e-6f);
    const float2 d = dir * o / size;
    sum += (src.SampleLevel(RemixFxSceneLinearSampler, uv + d, 0.0f) +
            src.SampleLevel(RemixFxSceneLinearSampler, uv - d, 0.0f)) * w;
    total += 2.0f * w;
  }
  return sum / total;
}

// ---- Blur chain (half size) ----

[shader("compute")]
[numthreads(8, 8, 1)]
void downMain(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel >= cb.dispatchSize)) return;
  if (!blurNeeded() && bloomAmount() <= 0.0f) return;
  // The bilinear tap at the centre of each 2x2 block is their average.
  HalfOut[pixel] = float4(InputColor.SampleLevel(passUv(pixel), 0.0f).rgb, 1.0f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void blurHMain(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel >= cb.dispatchSize)) return;
  if (!blurNeeded()) return;
  HalfHOut[pixel] = gaussian(Half, passUv(pixel), float2(1, 0), float2(cb.dispatchSize), blurSigmaHalf());
}

[shader("compute")]
[numthreads(8, 8, 1)]
void blurVMain(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel >= cb.dispatchSize)) return;
  if (!blurNeeded()) return;
  HalfHVOut[pixel] = gaussian(HalfH, passUv(pixel), float2(0, 1), float2(cb.dispatchSize), blurSigmaHalf());
}

// ---- Glow chain (quarter size) ----

// The game's bright pass: what is above the threshold, in gamma values.
[shader("compute")]
[numthreads(8, 8, 1)]
void glowInMain(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel >= cb.dispatchSize)) return;
  if (bloomAmount() <= 0.0f) return;
  const float3 c = toGamma(Half.SampleLevel(RemixFxSceneLinearSampler, passUv(pixel), 0.0f).rgb);
  const float t = saturate(param(kBloomThreshold));
  const float3 bright = max(c - t, 0.0f) / max(1.0f - t, 1e-3f);
  GlowOut[pixel] = float4(bright, 1.0f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void glowHMain(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel >= cb.dispatchSize)) return;
  if (bloomAmount() <= 0.0f) return;
  GlowHOut[pixel] = gaussian(Glow, passUv(pixel), float2(1, 0), float2(cb.dispatchSize), glowSigmaQuarter());
}

[shader("compute")]
[numthreads(8, 8, 1)]
void glowVMain(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel >= cb.dispatchSize)) return;
  if (bloomAmount() <= 0.0f) return;
  GlowOut[pixel] = gaussian(GlowH, passUv(pixel), float2(0, 1), float2(cb.dispatchSize), glowSigmaQuarter());
}

// ---- The picture ----

float3 sampleScene(float2 uv) {
  return InputColor.SampleLevel(clamp(uv, 0.0f, 1.0f), 0.0f).rgb;
}

// The game's radial blur: the blur's length grows with the distance from the
// centre past `start` (ramp up) and shrinks again past `down start` (ramp
// down); samples run along the line to the centre. The game takes 5 to 13
// samples by its quality setting; this takes 16.
float3 radialBlur(float2 uv, float3 colour) {
  const float4 r = param4(kRadial);
  const float3 rc = param3(kRadialCentre);
  const float s = r.x * strength();
  if (s <= 0.0f) return colour;
  float2 toCentre = rc.yz - uv;
  const float dist = length(toCentre);
  if (dist <= 1e-5f) return colour;
  toCentre /= dist;
  const float up = max(dist - r.z, 0.0f);
  const float down = max(dist - rc.x, 0.0f);
  const float a = up > 0.0f ? s * (1.0f - 1.0f / (r.y * up + 1.0f)) : 0.0f;
  const float b = down > 0.0f ? s * (1.0f - 1.0f / (r.w * down + 1.0f)) : 0.0f;
  const float len = max(a - b, 0.0f);
  if (len <= 1e-5f) return colour;
  float3 sum = 0.0f;
  [unroll] for (int i = 0; i < 16; i++) {
    const float t = (float(i) / 15.0f) * 2.0f - 1.0f;
    sum += sampleScene(uv + toCentre * len * t);
  }
  return sum / 16.0f;
}

// The game's double vision: two copies of the picture offset both ways along
// a direction that turns once every 3.6 seconds, averaged; toward the edges
// it fades into the blurred picture by the edge amount.
float3 doubleVision(float2 uv, float3 colour, float3 blurred, bool haveBlur) {
  const float2 dv = param2(kDoubleVision) * strength();
  if (dv.x <= 0.0f && dv.y <= 0.0f) return colour;
  const float angle = cb.timeSeconds / 3.6f * 6.2831853f;
  const float2 o = float2(sin(angle), cos(angle)) * dv.x;
  const float3 pair = (sampleScene(uv - o) + sampleScene(uv + o)) * 0.5f;
  const float edge = min(length((uv - 0.5f) * 2.0f) * dv.y, 1.0f);
  return haveBlur ? lerp(pair, blurred, edge) : pair;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID) {
  if (any(pixel >= cb.imageSize)) return;
  const float2 uv = (float2(pixel) + 0.5f) * cb.invImageSize;
  const float4 source = InputColor.SampleLevel(uv, 0.0f);
  const float s = strength();

  // Geometry first (on linear display values).
  float3 c = source.rgb;
  c = radialBlur(uv, c);
  const bool haveBlur = blurNeeded();
  const float3 blurred = haveBlur ? HalfHV.SampleLevel(RemixFxSceneLinearSampler, uv, 0.0f).rgb : c;
  c = doubleVision(uv, c, blurred, haveBlur);
  if (haveBlur && max(param(kBlur), 0.0f) * s > 0.0f) {
    // The game blends the blurred picture in fully once its radius reaches 1.
    c = lerp(c, blurred, saturate(param(kBlur) * s));
  }
  const float glow = bloomAmount();
  if (glow > 0.0f) {
    c += toLinear(Glow.SampleLevel(RemixFxSceneLinearSampler, uv, 0.0f).rgb) * glow;
  }

  // Colour, in the game's gamma values and order.
  float3 g = toGamma(c);
  const float4 cin = param4(kCinematic);
  const float sat = lerp(1.0f, cin.x, s);
  const float bright = lerp(1.0f, cin.y, s);
  const float contrast = lerp(1.0f, cin.z, s);
  const float lum = dot(g, kLuma);
  g = lerp(float3(lum, lum, lum), g, sat);
  const float4 tint = param4(kTint);
  g = lerp(g, lum * tint.rgb, saturate(tint.a) * s);
  g = contrast * (bright * g - cin.w) + cin.w;
  const float4 fade = param4(kFade);
  g = lerp(g, fade.rgb, saturate(fade.a) * s);

  OutputColor[pixel] = float4(toLinear(g), source.a);
}
