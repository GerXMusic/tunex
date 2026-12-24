#include "Theme.h"

// Premium dark theme palette â€” refined depth with warm accent highlights
// Background hierarchy: BACKGROUND < SURFACE < SURFACE_ALT < SURFACE_RAISED
// Each layer is subtly brighter, creating natural elevation perception.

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
juce::Colour APP_COLOR_SECONDARY            = juce::Colour(0xFF59C3D8u);  // Teal-cyan complement

// â”€â”€ Waveform â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
juce::Colour APP_COLOR_WAVEFORM             = juce::Colour(0xFF232830u);  // Waveform background tint

// â”€â”€ Knobs & shadows â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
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

namespace
{
int activeThemeMode = 0;
int activeAccentHue = 0;

juce::Colour withAlphaFrom(juce::Colour base, juce::uint32 alpha)
{
    return base.withAlpha(static_cast<float>((alpha >> 24) & 0xff) / 255.0f);
}
} // namespace

int currentAccentHue()
{
    return activeAccentHue;
}

int currentThemeMode()
{
    return activeThemeMode;
}

void applyUiTheme(int themeMode, int accentHue)
{
    activeThemeMode = themeMode == 1 ? 1 : 0;
    activeAccentHue = juce::jlimit(0, 7, accentHue);
    const bool light = activeThemeMode == 1;

    if (light)
    {
        APP_COLOR_BACKGROUND = juce::Colour(0xFFECEEF2u);
        APP_COLOR_SURFACE = juce::Colour(0xFFF7F8FAu);
        APP_COLOR_SURFACE_ALT = juce::Colour(0xFFE3E6EBu);
        APP_COLOR_SURFACE_RAISED = juce::Colour(0xFFFFFFFFu);
        APP_COLOR_BORDER = juce::Colour(0xFFC9CED7u);
        APP_COLOR_BORDER_SUBTLE = juce::Colour(0xFFD9DDE4u);
        APP_COLOR_BORDER_HIGHLIGHT = juce::Colour(0xFFA8B1BFu);
        APP_COLOR_GRID = juce::Colour(0xFFD5DAE2u);
        APP_COLOR_GRID_BAR = juce::Colour(0xFFAEB7C4u);
        APP_COLOR_TIMELINE = juce::Colour(0xFFE4E7EDu);
        APP_COLOR_PIANO_WHITE = juce::Colour(0xFFF3F5F8u);
        APP_COLOR_PIANO_BLACK = juce::Colour(0xFFBCC4D0u);
        APP_COLOR_PIANO_TEXT = juce::Colour(0xFF1D222Au);
        APP_COLOR_PIANO_TEXT_DIM = juce::Colour(0xFF667180u);
        APP_COLOR_TEXT_PRIMARY = juce::Colour(0xFF1B1F26u);
        APP_COLOR_TEXT_MUTED = juce::Colour(0xFF576170u);
        APP_COLOR_PITCH_CURVE = juce::Colour(0xFF163B5Cu);
        APP_COLOR_WAVEFORM = juce::Colour(0xFFDCE2EBu);
        APP_COLOR_KNOB_SHADOW = juce::Colour(0xFFA8B1BFu);
        APP_COLOR_ALERT_WARNING = juce::Colour(0xFFB36B00u);
        APP_COLOR_ALERT_ERROR = juce::Colour(0xFFC62828u);
        APP_COLOR_OVERLAY_DIM = juce::Colour(0x66000000u);
        APP_COLOR_OVERLAY_SHADOW = juce::Colour(0x50000000u);
        APP_COLOR_SELECTION_OVERLAY = juce::Colour(0x18000000u);
        APP_COLOR_RAIL = juce::Colour(0xFFDFE4EBu);
        APP_COLOR_RAIL_ACTIVE = juce::Colour(0xFFD1D9E4u);
        APP_COLOR_RAIL_ICON = juce::Colour(0xFF475466u);
        APP_COLOR_DRAWER = juce::Colour(0xFFF1F3F7u);
        APP_COLOR_DRAWER_HEADER = juce::Colour(0xFFE1E6EEu);
        APP_COLOR_CANVAS_ROW_WHITE = juce::Colour(0xFFF2F4F7u);
        APP_COLOR_CANVAS_ROW_BLACK = juce::Colour(0xFFE5E9EFu);
        APP_COLOR_NOTE_WAVE = juce::Colour(0xFF1E4B75u);
        APP_COLOR_NOTE_IN_TUNE = juce::Colour(0xFF2E7A54u);
        APP_COLOR_NOTE_OUT_OF_TUNE = juce::Colour(0xFFB86A12u);
        APP_COLOR_PLAYHEAD = juce::Colour(0xFF1B1F26u);
        APP_COLOR_ACCENT_WARM = juce::Colour(0xFFC27620u);
        APP_COLOR_ACCENT_SELECT = juce::Colour(0xFFC68A00u);
        APP_COLOR_TOOL_PILL = juce::Colour(0xF0FFFFFFu);
        APP_COLOR_TIMELINE_TEXT = juce::Colour(0xFF4C5868u);
        APP_COLOR_SCROLLBAR_THUMB = juce::Colour(0xFF9EA8B6u);
        APP_COLOR_SCROLLBAR_TRACK = juce::Colour(0xFFE1E5ECu);
    }
    else
    {
        APP_COLOR_BACKGROUND = juce::Colour(0xFF1B1D21u);
        APP_COLOR_SURFACE = juce::Colour(0xFF17191Du);
        APP_COLOR_SURFACE_ALT = juce::Colour(0xFF101114u);
        APP_COLOR_SURFACE_RAISED = juce::Colour(0xFF23262Cu);
        APP_COLOR_BORDER = juce::Colour(0xFF2C3038u);
        APP_COLOR_BORDER_SUBTLE = juce::Colour(0xFF22252Bu);
        APP_COLOR_BORDER_HIGHLIGHT = juce::Colour(0xFF3E454Fu);
        APP_COLOR_GRID = juce::Colour(0xFF2C3038u);
        APP_COLOR_GRID_BAR = juce::Colour(0xFF3E454Fu);
        APP_COLOR_TIMELINE = juce::Colour(0xFF1E2127u);
        APP_COLOR_PIANO_WHITE = juce::Colour(0xFF30343Cu);
        APP_COLOR_PIANO_BLACK = juce::Colour(0xFF1C1F25u);
        APP_COLOR_PIANO_TEXT = juce::Colour(0xFFD5D9E0u);
        APP_COLOR_PIANO_TEXT_DIM = juce::Colour(0xFF818994u);
        APP_COLOR_TEXT_PRIMARY = juce::Colour(0xFFE8EBF0u);
        APP_COLOR_TEXT_MUTED = juce::Colour(0xFFA6AEB8u);
        APP_COLOR_PITCH_CURVE = juce::Colour(0xFFEAF6FFu);
        APP_COLOR_WAVEFORM = juce::Colour(0xFF232830u);
        APP_COLOR_KNOB_SHADOW = juce::Colour(0xFF08090Du);
        APP_COLOR_ALERT_WARNING = juce::Colour(0xFFFFB626u);
        APP_COLOR_ALERT_ERROR = juce::Colour(0xFFFF4D5Au);
        APP_COLOR_OVERLAY_DIM = juce::Colour(0xC0000008u);
        APP_COLOR_OVERLAY_SHADOW = juce::Colour(0xA0000008u);
        APP_COLOR_SELECTION_OVERLAY = juce::Colour(0x18000000u);
        APP_COLOR_RAIL = juce::Colour(0xFF141619u);
        APP_COLOR_RAIL_ACTIVE = juce::Colour(0xFF23272Eu);
        APP_COLOR_RAIL_ICON = juce::Colour(0xFFA2AAB6u);
        APP_COLOR_DRAWER = juce::Colour(0xFF191C21u);
        APP_COLOR_DRAWER_HEADER = juce::Colour(0xFF20242Au);
        APP_COLOR_CANVAS_ROW_WHITE = juce::Colour(0xFF202329u);
        APP_COLOR_CANVAS_ROW_BLACK = juce::Colour(0xFF1A1D22u);
        APP_COLOR_NOTE_WAVE = juce::Colour(0xFFDCEFFF);
        APP_COLOR_NOTE_IN_TUNE = juce::Colour(0xFF2E6E9Eu);
        APP_COLOR_NOTE_OUT_OF_TUNE = juce::Colour(0xFFC47A2Eu);
        APP_COLOR_PLAYHEAD = juce::Colour(0xFFE8EFF7u);
        APP_COLOR_ACCENT_WARM = juce::Colour(0xFFE0A34Cu);
        APP_COLOR_ACCENT_SELECT = juce::Colour(0xFFFFD166u);
        APP_COLOR_TOOL_PILL = juce::Colour(0xF01D2127u);
        APP_COLOR_TIMELINE_TEXT = juce::Colour(0xFF9AA3AFu);
        APP_COLOR_SCROLLBAR_THUMB = juce::Colour(0xFF565656u);
        APP_COLOR_SCROLLBAR_TRACK = juce::Colour(0xFF0D0B0Bu);
    }

    struct Accent
    {
        juce::uint32 primary, glow, secondary, note, selected, hover;
    };
    static const Accent accents[8] = {
        {0xFF2E8FD6u, 0xFF8ED2FFu, 0xFF59C3D8u, 0xFF2E6E9Eu, 0xFF78C4F0u, 0xFF3E85B8u},
        {0xFFD97324u, 0xFFFFC28Au, 0xFFF0A64Au, 0xFF9A5620u, 0xFFF7B776u, 0xFFB86D30u},
        {0xFF8A68DCu, 0xFFD6C5FFu, 0xFFA88AEEu, 0xFF6248A6u, 0xFFC5B0FFu, 0xFF765CC2u},
        {0xFFD95694u, 0xFFFFC0D8u, 0xFFED7AAFu, 0xFF923763u, 0xFFFFA9C9u, 0xFFC0608Fu},
        {0xFF35A363u, 0xFF9EE8BBu, 0xFF64C88Au, 0xFF276B46u, 0xFF8CE0ADu, 0xFF3D8C5Au},
        {0xFFD14E4Eu, 0xFFFFB4ADu, 0xFFEC7878u, 0xFF8B3333u, 0xFFFFA199u, 0xFFB94B4Bu},
        {0xFF858F9Du, 0xFFCCD5E0u, 0xFFA3AEBCu, 0xFF596474u, 0xFFC2CCD8u, 0xFF748091u},
        {0xFFD2A21Fu, 0xFFFFE28Au, 0xFFE8B93Eu, 0xFF8C6A1Bu, 0xFFF7D071u, 0xFFB58A2Au},
    };
    const auto& accent = accents[activeAccentHue];
    APP_COLOR_PRIMARY = juce::Colour(accent.primary);
    APP_COLOR_PRIMARY_GLOW = juce::Colour(accent.glow);
    APP_COLOR_SECONDARY = juce::Colour(accent.secondary);
    APP_COLOR_NOTE_NORMAL = juce::Colour(accent.note);
    APP_COLOR_NOTE_SELECTED = juce::Colour(accent.selected);
    APP_COLOR_NOTE_HOVER = juce::Colour(accent.hover);
    APP_COLOR_SELECTION_HIGHLIGHT = withAlphaFrom(juce::Colour(accent.primary), 0x40000000u);
    APP_COLOR_SELECTION_HIGHLIGHT_STRONG =
        withAlphaFrom(juce::Colour(accent.primary), 0xC0000000u);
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
