#include "Theme.h"
#include "../../UI/PianoRoll/RegionNoteStyle.h"
#include "../../UI/Components/DarkLookAndFeel.h"
#include <algorithm>
#include <cmath>

// 0.6.5 (D-531): neutral graphite/light palette with runtime accent tokens.
// Backgrounds stay neutral (no blue cast); accents live on controls, notes
// and selection only.

// â”€â”€ Core backgrounds â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
// Neutral graphite, closer to a Melodyne/SynthV editor than to the old
// blue-black. The hierarchy still goes BACKGROUND < SURFACE < ALT < RAISED.
juce::Colour APP_COLOR_BACKGROUND          = juce::Colour(0xFF1B1D21u);  // Editor base
juce::Colour APP_COLOR_SURFACE             = juce::Colour(0xFF17191Du);  // Primary surface
juce::Colour APP_COLOR_SURFACE_ALT         = juce::Colour(0xFF101114u);  // Recessed/inset surface (controls, inputs)
juce::Colour APP_COLOR_SURFACE_RAISED      = juce::Colour(0xFF23262Cu);  // Elevated cards/popups

// â”€â”€ Borders â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_BORDER              = juce::Colour(0xFF2C3038u);  // Standard border
juce::Colour APP_COLOR_BORDER_SUBTLE       = juce::Colour(0xFF22252Bu);  // Barely visible divider
juce::Colour APP_COLOR_BORDER_HIGHLIGHT    = juce::Colour(0xFF3E454Fu);  // Focus / active border

// â”€â”€ Piano roll grid & timeline â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_GRID                = juce::Colour(0xFF2C3038u);  // Subdivision lines
juce::Colour APP_COLOR_GRID_BAR            = juce::Colour(0xFF3E454Fu);  // Bar / beat lines
juce::Colour APP_COLOR_TIMELINE            = juce::Colour(0xFF1E2127u);  // Timeline ruler background

// â”€â”€ Piano keys â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_PIANO_WHITE         = juce::Colour(0xFF30343Cu);  // White key face
juce::Colour APP_COLOR_PIANO_BLACK         = juce::Colour(0xFF1C1F25u);  // Black key face
juce::Colour APP_COLOR_PIANO_TEXT          = juce::Colour(0xFFD5D9E0u);  // Active note label
juce::Colour APP_COLOR_PIANO_TEXT_DIM      = juce::Colour(0xFF818994u);  // Inactive note label

// â”€â”€ Text â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_TEXT_PRIMARY         = juce::Colour(0xFFE8EBF0u);  // High-contrast primary text
juce::Colour APP_COLOR_TEXT_MUTED           = juce::Colour(0xFFA6AEB8u);  // Secondary / caption text 

// â”€â”€ Pitch & notes â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_PITCH_CURVE          = juce::Colour(0xFFEAF6FFu);  // Pitch contour line
juce::Colour APP_COLOR_NOTE_NORMAL          = juce::Colour(0xFF2E6E9Eu);  // Default note block
juce::Colour APP_COLOR_NOTE_SELECTED        = juce::Colour(0xFF78C4F0u);  // Selected note (brighter)
juce::Colour APP_COLOR_NOTE_HOVER           = juce::Colour(0xFF3E85B8u);  // Hovered note

// â”€â”€ Accent colours â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_PRIMARY              = juce::Colour(0xFF2E8FD6u);  // Melodyne-style blue
juce::Colour APP_COLOR_PRIMARY_GLOW         = juce::Colour(0xFF8ED2FFu);  // Glow / highlight ring
juce::Colour APP_COLOR_ACCENT_INK           = juce::Colour(0xFF2E8FD6u);  // 0.6.8: contrast-safe accent strokes
juce::Colour APP_COLOR_SECONDARY            = juce::Colour(0xFF59C3D8u);  // Teal-cyan complement

// â”€â”€ Waveform â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_WAVEFORM             = juce::Colour(0xFF232830u);  // Waveform background tint

// â”€â”€ Knobs & shadows â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
// 0.6.5: these are the live default tokens (kept as variables so existing
// tests and callers keep the old name; applyUiTheme rewrites them).
juce::Colour APP_COLOR_BUTTON = juce::Colour(0xFF333333u);
juce::Colour APP_COLOR_BUTTON_ACTIVE = juce::Colour(0xFF454545u);
juce::Colour APP_COLOR_MENU_HIGHLIGHT = juce::Colour(0xFF454545u);
juce::Colour APP_COLOR_TOOLBAR = juce::Colour(0xFF202020u);
juce::Colour APP_COLOR_TOOLBAR_INSET = juce::Colour(0xFF161616u);
juce::Colour APP_COLOR_NOTE_BODY_CENTRE = juce::Colour(0xFF5E93D6u);
juce::Colour APP_COLOR_NOTE_BODY_SIDE = juce::Colour(0xFF304861u);
juce::Colour APP_COLOR_NOTE_OUTLINE = juce::Colour(0xFF17314Eu);
juce::Colour APP_COLOR_NOTE_HIGHLIGHT = juce::Colour(0xFFF7F7F7u);

juce::Colour APP_COLOR_KNOB_SHADOW          = juce::Colour(0xFF08090Du);  // Deep knob drop-shadow

// â”€â”€ Alerts â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_ALERT_WARNING        = juce::Colour(0xFFFFB626u);  // Warm amber warning
juce::Colour APP_COLOR_ALERT_ERROR          = juce::Colour(0xFFFF4D5Au);  // Softer red error

// â”€â”€ Overlays & selections â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_OVERLAY_DIM          = juce::Colour(0xC0000008u);  // Modal backdrop (slightly blue-black)
juce::Colour APP_COLOR_OVERLAY_SHADOW       = juce::Colour(0xA0000008u);  // Drop-shadow fill
juce::Colour APP_COLOR_SELECTION_OVERLAY    = juce::Colour(0x18000000u);  // Rubber-band fill
juce::Colour APP_COLOR_SELECTION_HIGHLIGHT  = juce::Colour(0x406C5AFFu);  // Selection tint (matches primary)
juce::Colour APP_COLOR_SELECTION_HIGHLIGHT_STRONG = juce::Colour(0xC06C5AFFu); // Strong selection

// â”€â”€ Title bar (macOS traffic lights & Windows close hover) â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_TITLEBAR_CLOSE_MAC    = juce::Colour(0xFFFF5F57u);
juce::Colour APP_COLOR_TITLEBAR_MINIMIZE_MAC = juce::Colour(0xFFFEBC2Eu);
juce::Colour APP_COLOR_TITLEBAR_MAXIMIZE_MAC = juce::Colour(0xFF28C840u);
juce::Colour APP_COLOR_TITLEBAR_CLOSE_HOVER  = juce::Colour(0xFFE81123u);

// â”€â”€ Scrollbars â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_SCROLLBAR_THUMB      = juce::Colour(0xFF565656u);  // Thumb
juce::Colour APP_COLOR_SCROLLBAR_TRACK      = juce::Colour(0xFF0D0B0Bu);  // Recessed gutter

// â”€â”€ Melodyne-style editor chrome â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_RAIL                 = juce::Colour(0xFF141619u);
juce::Colour APP_COLOR_RAIL_ACTIVE          = juce::Colour(0xFF23272Eu);
juce::Colour APP_COLOR_RAIL_ICON            = juce::Colour(0xFFA2AAB6u);
juce::Colour APP_COLOR_DRAWER               = juce::Colour(0xFF191C21u);
juce::Colour APP_COLOR_DRAWER_HEADER        = juce::Colour(0xFF20242Au);
juce::Colour APP_COLOR_CANVAS_ROW_WHITE     = juce::Colour(0xFF202329u);
juce::Colour APP_COLOR_CANVAS_ROW_BLACK     = juce::Colour(0xFF1A1D22u);
juce::Colour APP_COLOR_NOTE_WAVE            = juce::Colour(0xFFDCEFFF);
juce::Colour APP_COLOR_NOTE_IN_TUNE         = juce::Colour(0xFF2E6E9Eu);
juce::Colour APP_COLOR_NOTE_OUT_OF_TUNE     = juce::Colour(0xFFC47A2Eu);
juce::Colour APP_COLOR_PLAYHEAD             = juce::Colour(0xFFE8EFF7u);
juce::Colour APP_COLOR_ACCENT_WARM          = juce::Colour(0xFFE0A34Cu);
juce::Colour APP_COLOR_ACCENT_SELECT        = juce::Colour(0xFFFFD166u);
juce::Colour APP_COLOR_TOOL_PILL            = juce::Colour(0xF01D2127u);
juce::Colour APP_COLOR_TIMELINE_TEXT        = juce::Colour(0xFF9AA3AFu);

// 0.6.5: the note gradient lives in RegionNoteStyle and applyUiTheme updates
// it through setRegionNoteColours(); nothing fixed remains.

namespace
{
int activeThemeMode = 0;
int activeAccentHue = 0;
int activeSaturation = 0;
int activeContrast = 0;
int activeBrightness = 0;

juce::Colour withAlphaFrom(juce::Colour base, juce::uint32 alpha)
{
    return base.withAlpha(static_cast<float>((alpha >> 24) & 0xff) / 255.0f);
}

float srgbToLinear(float channel)
  {
    return channel <= 0.04045f
               ? channel / 12.92f
               : std::pow((channel + 0.055f) / 1.055f, 2.4f);
  }

  float relativeLuminance(juce::Colour colour)
  {
    const float r = srgbToLinear(colour.getFloatRed());
    const float g = srgbToLinear(colour.getFloatGreen());
    const float b = srgbToLinear(colour.getFloatBlue());
    return 0.2126f * r + 0.7152f * g + 0.0722f * b;
  }

  float contrastRatio(juce::Colour a, juce::Colour b)
  {
    const float la = relativeLuminance(a);
    const float lb = relativeLuminance(b);
    return (juce::jmax(la, lb) + 0.05f) / (juce::jmin(la, lb) + 0.05f);
  }

  // 0.6.8: selected accent strokes in light mode must read on the active grey
  // rail for every hue (gold used to be almost invisible). Mix towards black
  // only as far as needed for the requested contrast.
  juce::Colour darkenUntilContrast(juce::Colour colour, juce::Colour background,
                                   float targetRatio)
  {
    if (contrastRatio(colour, background) >= targetRatio)
      return colour;
    float low = 0.0f;
    float high = 1.0f;
    juce::Colour best = juce::Colours::black;
    for (int i = 0; i < 14; ++i)
    {
      const float mid = (low + high) * 0.5f;
      const auto candidate =
          colour.interpolatedWith(juce::Colours::black, mid);
      if (contrastRatio(candidate, background) >= targetRatio)
      {
        best = candidate;
        high = mid;
      }
      else
      {
        low = mid;
      }
    }
    return best;
  }

  juce::Colour blendToward(juce::Colour from, juce::Colour toward,
                           float amount)
  {
    return from.interpolatedWith(toward, amount);
  }

  juce::Colour reachableContrast(juce::Colour from, juce::Colour target,
                                 juce::Colour background, float minRatio)
  {
    if (contrastRatio(target, background) < minRatio)
      return target;
    float low = 0.0f;
    float high = 1.0f;
    juce::Colour best = target;
    for (int i = 0; i < 16; ++i)
    {
      const float mid = (low + high) * 0.5f;
      const auto candidate = blendToward(from, target, mid);
      if (contrastRatio(candidate, background) >= minRatio)
      {
        best = candidate;
        high = mid;
      }
      else
      {
        low = mid;
      }
    }
    return best;
  }

  struct Accent
  {
    juce::uint32 primary, glow, secondary, note, selected, hover;
  };

// Persisted ids 0..7 stay fixed (blue, orange, violet, pink, green, red,
// grey, gold); the picker reorders only the display slots below.
const Accent kAccents[APP_ACCENT_COUNT] = {
    {0xFF2E8FD6u, 0xFF8ED2FFu, 0xFF59C3D8u, 0xFF2E6E9Eu, 0xFF78C4F0u, 0xFF3E85B8u},
    {0xFFD97324u, 0xFFFFC28Au, 0xFFF0A64Au, 0xFF9A5620u, 0xFFF7B776u, 0xFFB86D30u},
    {0xFF8A68DCu, 0xFFD6C5FFu, 0xFFA88AEEu, 0xFF6248A6u, 0xFFC5B0FFu, 0xFF765CC2u},
// 0.6.12: sakura pink (less magenta than the previous hue 3).
    {0xFFE88EA6u, 0xFFFFD3DFu, 0xFFF4A9BCu, 0xFFAD5B73u, 0xFFFFC0D2u, 0xFFD17E96u},
    {0xFF35A363u, 0xFF9EE8BBu, 0xFF64C88Au, 0xFF276B46u, 0xFF8CE0ADu, 0xFF3D8C5Au},
    {0xFFD14E4Eu, 0xFFFFB4ADu, 0xFFEC7878u, 0xFF8B3333u, 0xFFFFA199u, 0xFFB94B4Bu},
    {0xFF858F9Du, 0xFFCCD5E0u, 0xFFA3AEBCu, 0xFF596474u, 0xFFC2CCD8u, 0xFF748091u},
    // 0.6.7: warmer, brighter gold instead of the olive/ochre yellow.
    {0xFFF0B429u, 0xFFFFE08Au, 0xFFF7C552u, 0xFFA8791Cu, 0xFFFFD66Bu, 0xFFC9942Eu},
};

constexpr int kAccentDisplayOrder[APP_ACCENT_COUNT] = {6, 5, 1, 7, 4, 0, 2, 3};
} // namespace

int accentHueForDisplaySlot(int slot)
{
    return kAccentDisplayOrder[juce::jlimit(0, APP_ACCENT_COUNT - 1, slot)];
}

juce::Colour accentSwatchColour(int hue)
{
    return adjustThemeColour(
        juce::Colour(kAccents[juce::jlimit(0, APP_ACCENT_COUNT - 1, hue)].primary),
        activeSaturation, activeContrast, activeBrightness);
}

juce::Colour adjustThemeColour(juce::Colour colour, int saturation,
                              int contrast, int brightness)
{
    saturation = juce::jlimit(-100, 100, saturation);
    contrast = juce::jlimit(-100, 100, contrast);
    brightness = juce::jlimit(-100, 100, brightness);
    if (saturation == 0 && contrast == 0 && brightness == 0)
        return colour;

    const float alpha = colour.getFloatAlpha();
    float r = colour.getFloatRed();
    float g = colour.getFloatGreen();
    float b = colour.getFloatBlue();

    if (saturation != 0)
    {
        const float hue = colour.getHue();
        const float sat = juce::jlimit(
            0.0f, 1.0f, colour.getSaturation() *
                           (1.0f + static_cast<float>(saturation) / 100.0f));
        const float val = colour.getBrightness();
        const auto saturated = juce::Colour::fromHSV(hue, sat, val, alpha);
        r = saturated.getFloatRed();
        g = saturated.getFloatGreen();
        b = saturated.getFloatBlue();
    }

    if (contrast != 0)
    {
        // 0.6.9: keep contrast usable at -100. A full flatten (factor 0) made
        // every surface and glyph the same grey; bound the multiplier instead.
        const float amount = static_cast<float>(contrast) / 100.0f;
        const float factor =
            1.0f + amount * (amount >= 0.0f ? 0.35f : 0.28f);
        r = (r - 0.5f) * factor + 0.5f;
        g = (g - 0.5f) * factor + 0.5f;
        b = (b - 0.5f) * factor + 0.5f;
    }

    if (brightness != 0)
    {
        // 0.6.9: brightness is an exposure multiplier clamped to [0.70,
        // 1.30]. Mixing to pure black/white at the extremes collapsed text
        // and surfaces together; scaling preserves their relative contrast.
        const float amount = static_cast<float>(brightness) / 100.0f;
        const float factor = 1.0f + amount * 0.30f;
        r *= factor;
        g *= factor;
        b *= factor;
    }

    return juce::Colour::fromFloatRGBA(juce::jlimit(0.0f, 1.0f, r),
                                       juce::jlimit(0.0f, 1.0f, g),
                                       juce::jlimit(0.0f, 1.0f, b), alpha);
}

int currentAccentHue()
{
    return activeAccentHue;
}

int currentThemeMode()
{
    return activeThemeMode;
}

juce::Colour activeIconInkColour()
{
    // 0.6.12: on the mid-grey theme a darkened accent read as a black glyph
    // beside the light inactive icons. Use the light accent glow there, just
    // like the dark theme; only the light theme needs the dark contrast ink.
    return currentThemeMode() == 1 ? APP_COLOR_ACCENT_INK
                                   : APP_COLOR_PRIMARY_GLOW;
}

juce::Colour ensureReadableColour(juce::Colour colour, juce::Colour background,
                                  float minContrast, bool preferLighter)
{
    minContrast = juce::jmax(1.0f, minContrast);
    if (contrastRatio(colour, background) >= minContrast)
        return colour;

    const auto lighter =
        reachableContrast(colour, juce::Colours::white, background, minContrast);
    const auto darker =
        reachableContrast(colour, juce::Colours::black, background, minContrast);
    const bool lighterOk = contrastRatio(lighter, background) >= minContrast;
    const bool darkerOk = contrastRatio(darker, background) >= minContrast;
    if (lighterOk && darkerOk)
        return preferLighter ? lighter : darker;
    if (lighterOk)
        return lighter;
    if (darkerOk)
        return darker;
    return contrastRatio(lighter, background) >=
                   contrastRatio(darker, background)
               ? lighter
               : darker;
}

void applyUiTheme(int themeMode, int accentHue, int saturation,
                  int contrast, int brightness)
{
    activeThemeMode = juce::jlimit(0, 2, themeMode);
    activeAccentHue = juce::jlimit(0, 7, accentHue);
    activeSaturation = juce::jlimit(-100, 100, saturation);
    activeContrast = juce::jlimit(-100, 100, contrast);
    activeBrightness = juce::jlimit(-100, 100, brightness);
    const bool light = activeThemeMode == 1;
    const bool grey = activeThemeMode == 2;

    if (light)
    {
        // 0.6.6: slightly greyer light palette so white/grey marks (F0, eyes,
        // selected tools) keep contrast; still neutral, never dark.
        APP_COLOR_BACKGROUND = juce::Colour(0xFFE0E0E0u);
        APP_COLOR_SURFACE = juce::Colour(0xFFEBEBEBu);
        APP_COLOR_SURFACE_ALT = juce::Colour(0xFFD5D5D5u);
        APP_COLOR_SURFACE_RAISED = juce::Colour(0xFFF5F5F5u);
        APP_COLOR_BORDER = juce::Colour(0xFFB9B9B9u);
        APP_COLOR_BORDER_SUBTLE = juce::Colour(0xFFCBCBCBu);
        APP_COLOR_BORDER_HIGHLIGHT = juce::Colour(0xFF8F8F8Fu);
        APP_COLOR_GRID = juce::Colour(0xFFC0C0C0u);
        APP_COLOR_GRID_BAR = juce::Colour(0xFF989898u);
        APP_COLOR_TIMELINE = juce::Colour(0xFFD9D9D9u);
        APP_COLOR_PIANO_WHITE = juce::Colour(0xFFEEEEEEu);
        APP_COLOR_PIANO_BLACK = juce::Colour(0xFFA6A6A6u);
        APP_COLOR_PIANO_TEXT = juce::Colour(0xFF171717u);
        APP_COLOR_PIANO_TEXT_DIM = juce::Colour(0xFF555555u);
        APP_COLOR_TEXT_PRIMARY = juce::Colour(0xFF171717u);
        APP_COLOR_TEXT_MUTED = juce::Colour(0xFF4A4A4Au);
        APP_COLOR_PITCH_CURVE = juce::Colour(0xFF1A1A1Au);
        APP_COLOR_WAVEFORM = juce::Colour(0xFFCFCFCFu);
        APP_COLOR_KNOB_SHADOW = juce::Colour(0xFF8A8A8Au);
        APP_COLOR_ALERT_WARNING = juce::Colour(0xFF9A5A00u);
        APP_COLOR_ALERT_ERROR = juce::Colour(0xFFB3261Eu);
        APP_COLOR_OVERLAY_DIM = juce::Colour(0x66000000u);
        APP_COLOR_OVERLAY_SHADOW = juce::Colour(0x50000000u);
        APP_COLOR_SELECTION_OVERLAY = juce::Colour(0x18000000u);
        APP_COLOR_RAIL = juce::Colour(0xFFD2D2D2u);
        APP_COLOR_RAIL_ACTIVE = juce::Colour(0xFFBEBEBEu);
        APP_COLOR_RAIL_ICON = juce::Colour(0xFF303030u);
        APP_COLOR_DRAWER = juce::Colour(0xFFE7E7E7u);
        APP_COLOR_DRAWER_HEADER = juce::Colour(0xFFD8D8D8u);
        APP_COLOR_CANVAS_ROW_WHITE = juce::Colour(0xFFF1F1F1u);
        APP_COLOR_CANVAS_ROW_BLACK = juce::Colour(0xFFE3E3E3u);
        APP_COLOR_NOTE_WAVE = juce::Colour(0xFF173C60u);
        APP_COLOR_NOTE_IN_TUNE = juce::Colour(0xFF235C3Cu);
        APP_COLOR_NOTE_OUT_OF_TUNE = juce::Colour(0xFF9E5306u);
        APP_COLOR_PLAYHEAD = juce::Colour(0xFF1A1A1Au);
        APP_COLOR_ACCENT_WARM = juce::Colour(0xFF8F4E06u);
        APP_COLOR_ACCENT_SELECT = juce::Colour(0xFF9A6500u);
        APP_COLOR_TOOL_PILL = juce::Colour(0xF0F5F5F5u);
        APP_COLOR_TIMELINE_TEXT = juce::Colour(0xFF3D3D3Du);
        APP_COLOR_SCROLLBAR_THUMB = juce::Colour(0xFF808080u);
        APP_COLOR_SCROLLBAR_TRACK = juce::Colour(0xFFC9C9C9u);
        APP_COLOR_TOOLBAR = juce::Colour(0xFFE4E4E4u);
        APP_COLOR_TOOLBAR_INSET = juce::Colour(0xFFD2D2D2u);
    }
    else if (grey)
    {
        // 0.6.9: neutral mid-grey palette between dark and light, with light
        // text and balanced contrast at every hierarchy level.
        APP_COLOR_BACKGROUND = juce::Colour(0xFF555555u);
        APP_COLOR_SURFACE = juce::Colour(0xFF5D5D5Du);
        APP_COLOR_SURFACE_ALT = juce::Colour(0xFF484848u);
        APP_COLOR_SURFACE_RAISED = juce::Colour(0xFF666666u);
        // 0.6.12: stronger gray hierarchy: visible borders, darker neutral
        // buttons with light text, and almost no accent tint in the fills so
        // they never turn muddy brown beside the orange accent.
        APP_COLOR_BORDER = juce::Colour(0xFF949494u);
        APP_COLOR_BORDER_SUBTLE = juce::Colour(0xFF7A7A7Au);
        APP_COLOR_BORDER_HIGHLIGHT = juce::Colour(0xFFB2B2B2u);
        APP_COLOR_GRID = juce::Colour(0xFF6A6A6Au);
        APP_COLOR_GRID_BAR = juce::Colour(0xFF868686u);
        APP_COLOR_TIMELINE = juce::Colour(0xFF5E5E5Eu);
        APP_COLOR_PIANO_WHITE = juce::Colour(0xFF747474u);
        APP_COLOR_PIANO_BLACK = juce::Colour(0xFF3E3E3Eu);
        APP_COLOR_PIANO_TEXT = juce::Colour(0xFFF5F5F5u);
        APP_COLOR_PIANO_TEXT_DIM = juce::Colour(0xFFD0D0D0u);
        APP_COLOR_TEXT_PRIMARY = juce::Colour(0xFFF7F7F7u);
        APP_COLOR_TEXT_MUTED = juce::Colour(0xFFD4D4D4u);
        APP_COLOR_PITCH_CURVE = juce::Colour(0xFFF5F5F5u);
        APP_COLOR_WAVEFORM = juce::Colour(0xFF4D4D4Du);
        APP_COLOR_KNOB_SHADOW = juce::Colour(0xFF222222u);
        APP_COLOR_ALERT_WARNING = juce::Colour(0xFFFFB626u);
        APP_COLOR_ALERT_ERROR = juce::Colour(0xFFFF4D5Au);
        APP_COLOR_OVERLAY_DIM = juce::Colour(0xB0000000u);
        APP_COLOR_OVERLAY_SHADOW = juce::Colour(0x90000000u);
        APP_COLOR_SELECTION_OVERLAY = juce::Colour(0x18000000u);
        APP_COLOR_RAIL = juce::Colour(0xFF484848u);
        APP_COLOR_RAIL_ACTIVE = juce::Colour(0xFF6E6E6Eu);
        APP_COLOR_RAIL_ICON = juce::Colour(0xFFDDDDDDu);
        APP_COLOR_DRAWER = juce::Colour(0xFF505050u);
        APP_COLOR_DRAWER_HEADER = juce::Colour(0xFF636363u);
        APP_COLOR_CANVAS_ROW_WHITE = juce::Colour(0xFF646464u);
        APP_COLOR_CANVAS_ROW_BLACK = juce::Colour(0xFF565656u);
        APP_COLOR_NOTE_WAVE = juce::Colour(0xFFF5F5F5u);
        APP_COLOR_NOTE_IN_TUNE = juce::Colour(0xFF2E8C62u);
        APP_COLOR_NOTE_OUT_OF_TUNE = juce::Colour(0xFFE0A040u);
        APP_COLOR_PLAYHEAD = juce::Colour(0xFFF5F5F5u);
        APP_COLOR_ACCENT_WARM = juce::Colour(0xFFE0A34Au);
        APP_COLOR_ACCENT_SELECT = juce::Colour(0xFFFFD166u);
        APP_COLOR_TOOL_PILL = juce::Colour(0xF04A4A4Au);
        APP_COLOR_TIMELINE_TEXT = juce::Colour(0xFFD0D0D0u);
        APP_COLOR_SCROLLBAR_THUMB = juce::Colour(0xFF9A9A9Au);
        APP_COLOR_SCROLLBAR_TRACK = juce::Colour(0xFF383838u);
        APP_COLOR_TOOLBAR = juce::Colour(0xFF585858u);
        APP_COLOR_TOOLBAR_INSET = juce::Colour(0xFF4C4C4Cu);
    }
    else
    {
        // Neutral graphite: no blue cast, no old blue accents on fixed parts.
        APP_COLOR_BACKGROUND = juce::Colour(0xFF1B1B1Bu);
        APP_COLOR_SURFACE = juce::Colour(0xFF181818u);
        APP_COLOR_SURFACE_ALT = juce::Colour(0xFF111111u);
        APP_COLOR_SURFACE_RAISED = juce::Colour(0xFF252525u);
        APP_COLOR_BORDER = juce::Colour(0xFF333333u);
        APP_COLOR_BORDER_SUBTLE = juce::Colour(0xFF2A2A2Au);
        APP_COLOR_BORDER_HIGHLIGHT = juce::Colour(0xFF484848u);
        APP_COLOR_GRID = juce::Colour(0xFF343434u);
        APP_COLOR_GRID_BAR = juce::Colour(0xFF4A4A4Au);
        APP_COLOR_TIMELINE = juce::Colour(0xFF222222u);
        APP_COLOR_PIANO_WHITE = juce::Colour(0xFF343434u);
        APP_COLOR_PIANO_BLACK = juce::Colour(0xFF1F1F1Fu);
        APP_COLOR_PIANO_TEXT = juce::Colour(0xFFDFDFDFu);
        APP_COLOR_PIANO_TEXT_DIM = juce::Colour(0xFF8C8C8Cu);
        APP_COLOR_TEXT_PRIMARY = juce::Colour(0xFFEBEBEBu);
        APP_COLOR_TEXT_MUTED = juce::Colour(0xFFA8A8A8u);
        APP_COLOR_PITCH_CURVE = juce::Colour(0xFFF2F2F2u);
        APP_COLOR_WAVEFORM = juce::Colour(0xFF282828u);
        APP_COLOR_KNOB_SHADOW = juce::Colour(0xFF080808u);
        APP_COLOR_ALERT_WARNING = juce::Colour(0xFFFFB626u);
        APP_COLOR_ALERT_ERROR = juce::Colour(0xFFFF4D5Au);
        APP_COLOR_OVERLAY_DIM = juce::Colour(0xC0000000u);
        APP_COLOR_OVERLAY_SHADOW = juce::Colour(0xA0000000u);
        APP_COLOR_SELECTION_OVERLAY = juce::Colour(0x18000000u);
        APP_COLOR_RAIL = juce::Colour(0xFF171717u);
        APP_COLOR_RAIL_ACTIVE = juce::Colour(0xFF2A2A2Au);
        APP_COLOR_RAIL_ICON = juce::Colour(0xFFAAAAAAu);
        APP_COLOR_DRAWER = juce::Colour(0xFF1E1E1Eu);
        APP_COLOR_DRAWER_HEADER = juce::Colour(0xFF262626u);
        APP_COLOR_CANVAS_ROW_WHITE = juce::Colour(0xFF242424u);
        APP_COLOR_CANVAS_ROW_BLACK = juce::Colour(0xFF1D1D1Du);
        APP_COLOR_NOTE_WAVE = juce::Colour(0xFFF4F4F4u);
        APP_COLOR_NOTE_IN_TUNE = juce::Colour(0xFF2E7A54u);
        APP_COLOR_NOTE_OUT_OF_TUNE = juce::Colour(0xFFC47A2Eu);
        APP_COLOR_PLAYHEAD = juce::Colour(0xFFF0F0F0u);
        APP_COLOR_ACCENT_WARM = juce::Colour(0xFFE0A34Au);
        APP_COLOR_ACCENT_SELECT = juce::Colour(0xFFFFD166u);
        APP_COLOR_TOOL_PILL = juce::Colour(0xF0222222u);
        APP_COLOR_TIMELINE_TEXT = juce::Colour(0xFFA0A0A0u);
        APP_COLOR_SCROLLBAR_THUMB = juce::Colour(0xFF5E5E5Eu);
        APP_COLOR_SCROLLBAR_TRACK = juce::Colour(0xFF101010u);
        APP_COLOR_TOOLBAR = juce::Colour(0xFF202020u);
        APP_COLOR_TOOLBAR_INSET = juce::Colour(0xFF161616u);
    }

    const auto& accent = kAccents[activeAccentHue];
    APP_COLOR_PRIMARY = juce::Colour(accent.primary);
    APP_COLOR_PRIMARY_GLOW = juce::Colour(accent.glow);
    APP_COLOR_SECONDARY = juce::Colour(accent.secondary);
    APP_COLOR_NOTE_NORMAL = juce::Colour(accent.note);
    APP_COLOR_NOTE_SELECTED = juce::Colour(accent.selected);
    APP_COLOR_NOTE_HOVER = juce::Colour(accent.hover);
    APP_COLOR_SELECTION_HIGHLIGHT = withAlphaFrom(juce::Colour(accent.primary), 0x40000000u);
    APP_COLOR_SELECTION_HIGHLIGHT_STRONG =
        withAlphaFrom(juce::Colour(accent.primary), 0xC0000000u);

    // 0.6.5 (D-531): derived UI controls. On white, buttons are neutral grey
    // with a slight tint of the chosen accent; the same rule works in dark.
    const auto neutralButton = light ? juce::Colour(0xFFD6D6D6u)
                              : grey ? juce::Colour(0xFF3A3A3Au)
                                     : juce::Colour(0xFF333333u);
    const auto neutralActive = light ? juce::Colour(0xFFC5C5C5u)
                              : grey ? juce::Colour(0xFF585858u)
                                     : juce::Colour(0xFF454545u);
    const float buttonTint = light ? 0.10f : (grey ? 0.0f : 0.12f);
    const float activeTint = light ? 0.24f : (grey ? 0.10f : 0.26f);
    APP_COLOR_BUTTON =
        neutralButton.interpolatedWith(APP_COLOR_PRIMARY, buttonTint);
    APP_COLOR_BUTTON_ACTIVE =
        neutralActive.interpolatedWith(APP_COLOR_PRIMARY, activeTint);
    // 0.6.7: selected menu items must stay unmistakable in light mode.
    const auto menuNeutral = light ? juce::Colour(0xFF969696u)
                            : grey ? juce::Colour(0xFF4A4A4Au)
                                   : neutralActive;
    APP_COLOR_MENU_HIGHLIGHT =
        menuNeutral.interpolatedWith(APP_COLOR_PRIMARY,
                                     light ? 0.20f : (grey ? 0.16f : 0.24f));

    // Note blobs follow the accent, with a gradient that keeps the waveform
    // and F0 curve legible on both canvases. The F0 line stays light on every
    // accent (the golden one used to flip it to black); gold gets a warmer,
    // less muddy edge so it reads as gold instead of brown.
    if (activeAccentHue == 7)
    {
        APP_COLOR_NOTE_BODY_CENTRE =
            light ? APP_COLOR_PRIMARY.darker(0.14f)
                  : APP_COLOR_PRIMARY.darker(0.16f);
        APP_COLOR_NOTE_BODY_SIDE =
            light ? APP_COLOR_PRIMARY.darker(0.30f)
                  : APP_COLOR_PRIMARY.darker(0.34f);
        APP_COLOR_NOTE_OUTLINE =
            APP_COLOR_PRIMARY.darker(light ? 0.48f : 0.50f);
    }
    else
    {
        APP_COLOR_NOTE_BODY_CENTRE =
            light ? APP_COLOR_PRIMARY.darker(0.12f)
                  : APP_COLOR_PRIMARY.brighter(0.05f);
        APP_COLOR_NOTE_BODY_SIDE =
            APP_COLOR_PRIMARY.darker(light ? 0.48f : 0.48f);
        APP_COLOR_NOTE_OUTLINE =
            APP_COLOR_PRIMARY.darker(light ? 0.62f : 0.64f);
    }
    APP_COLOR_NOTE_HIGHLIGHT = juce::Colour(0xFFF7F7F7u);

    // 0.6.8: the three theme grading faders apply to the whole UI palette and
    // to the accent-derived colours. F0/highlight stays fixed white so it
    // never turns black under a dark grade. The selected-accent stroke is
    // recomputed after grading to remain readable on light surfaces.
    juce::Colour* gradedTokens[] = {
        &APP_COLOR_BACKGROUND, &APP_COLOR_SURFACE, &APP_COLOR_SURFACE_ALT,
        &APP_COLOR_SURFACE_RAISED, &APP_COLOR_BORDER, &APP_COLOR_BORDER_SUBTLE,
        &APP_COLOR_BORDER_HIGHLIGHT, &APP_COLOR_GRID, &APP_COLOR_GRID_BAR,
        &APP_COLOR_TIMELINE, &APP_COLOR_PIANO_WHITE, &APP_COLOR_PIANO_BLACK,
        &APP_COLOR_PIANO_TEXT, &APP_COLOR_PIANO_TEXT_DIM,
        &APP_COLOR_TEXT_PRIMARY, &APP_COLOR_TEXT_MUTED,
        &APP_COLOR_PITCH_CURVE, &APP_COLOR_WAVEFORM, &APP_COLOR_KNOB_SHADOW,
        &APP_COLOR_ALERT_WARNING, &APP_COLOR_ALERT_ERROR,
        &APP_COLOR_OVERLAY_DIM, &APP_COLOR_OVERLAY_SHADOW,
        &APP_COLOR_SELECTION_OVERLAY, &APP_COLOR_RAIL,
        &APP_COLOR_RAIL_ACTIVE, &APP_COLOR_RAIL_ICON, &APP_COLOR_DRAWER,
        &APP_COLOR_DRAWER_HEADER, &APP_COLOR_CANVAS_ROW_WHITE,
        &APP_COLOR_CANVAS_ROW_BLACK, &APP_COLOR_NOTE_WAVE,
        &APP_COLOR_NOTE_IN_TUNE, &APP_COLOR_NOTE_OUT_OF_TUNE,
        &APP_COLOR_PLAYHEAD, &APP_COLOR_ACCENT_WARM,
        &APP_COLOR_ACCENT_SELECT, &APP_COLOR_TOOL_PILL,
        &APP_COLOR_TIMELINE_TEXT, &APP_COLOR_SCROLLBAR_THUMB,
        &APP_COLOR_SCROLLBAR_TRACK, &APP_COLOR_TOOLBAR,
        &APP_COLOR_TOOLBAR_INSET, &APP_COLOR_BUTTON,
        &APP_COLOR_BUTTON_ACTIVE, &APP_COLOR_MENU_HIGHLIGHT,
        &APP_COLOR_PRIMARY, &APP_COLOR_PRIMARY_GLOW, &APP_COLOR_SECONDARY,
        &APP_COLOR_NOTE_NORMAL, &APP_COLOR_NOTE_SELECTED,
        &APP_COLOR_NOTE_HOVER, &APP_COLOR_SELECTION_HIGHLIGHT,
        &APP_COLOR_SELECTION_HIGHLIGHT_STRONG,
        &APP_COLOR_NOTE_BODY_CENTRE, &APP_COLOR_NOTE_BODY_SIDE,
        &APP_COLOR_NOTE_OUTLINE};
    for (auto* token : gradedTokens)
        *token = adjustThemeColour(*token, activeSaturation, activeContrast,
                                   activeBrightness);

    APP_COLOR_ACCENT_INK =
        activeThemeMode != 0
            ? darkenUntilContrast(APP_COLOR_PRIMARY, APP_COLOR_RAIL_ACTIVE,
                                  4.5f)
            : APP_COLOR_PRIMARY;
    setRegionNoteColours(APP_COLOR_NOTE_BODY_CENTRE, APP_COLOR_NOTE_BODY_SIDE);

    // 0.6.5: refresh the shared LookAndFeel so every already-open standard
    // control follows the new mode and accent immediately.
    DarkLookAndFeel::getInstance().refreshThemeColors();
}

void refreshCanvasScrollBar(juce::ScrollBar& scrollBar)
{
    scrollBar.setColour(juce::ScrollBar::thumbColourId, APP_COLOR_SCROLLBAR_THUMB);
    scrollBar.setColour(juce::ScrollBar::trackColourId, APP_COLOR_SCROLLBAR_TRACK);
    scrollBar.setColour(juce::ScrollBar::backgroundColourId, APP_COLOR_SCROLLBAR_TRACK);
}

void refreshCanvasScrollBars(juce::Component& root)
{
    if (auto* bar = dynamic_cast<juce::ScrollBar*>(&root))
        refreshCanvasScrollBar(*bar);
    for (int i = 0; i < root.getNumChildComponents(); ++i)
        if (auto* child = root.getChildComponent(i))
            refreshCanvasScrollBars(*child);
}

void styleCanvasScrollBar(juce::ScrollBar& scrollBar)
{
    // Colours only - the default look and feel does the drawing, which is what
    // keeps this identical to the piano-roll bars. That renderer paints the
    // thumb and nothing else, so the gutter behind the bar is the host
    // component's job (see PianoRollComponent::paint, DraggablePanel::paint).
    scrollBar.setColour(juce::ScrollBar::thumbColourId, APP_COLOR_SCROLLBAR_THUMB);
    scrollBar.setColour(juce::ScrollBar::trackColourId, APP_COLOR_SCROLLBAR_TRACK);
    scrollBar.setColour(juce::ScrollBar::backgroundColourId, APP_COLOR_SCROLLBAR_TRACK);
}
