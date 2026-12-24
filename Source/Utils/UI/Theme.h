#pragma once

#include "../../JuceHeader.h"

// UI theme colors (defined in Theme.cpp)
extern juce::Colour APP_COLOR_BACKGROUND;
extern juce::Colour APP_COLOR_SURFACE;
extern juce::Colour APP_COLOR_SURFACE_ALT;
extern juce::Colour APP_COLOR_SURFACE_RAISED;
extern juce::Colour APP_COLOR_BORDER;
extern juce::Colour APP_COLOR_BORDER_SUBTLE;
extern juce::Colour APP_COLOR_BORDER_HIGHLIGHT;
extern juce::Colour APP_COLOR_GRID;
extern juce::Colour APP_COLOR_GRID_BAR;
extern juce::Colour APP_COLOR_TIMELINE;
extern juce::Colour APP_COLOR_PIANO_WHITE;
extern juce::Colour APP_COLOR_PIANO_BLACK;
extern juce::Colour APP_COLOR_PIANO_TEXT;
extern juce::Colour APP_COLOR_PIANO_TEXT_DIM;
extern juce::Colour APP_COLOR_TEXT_PRIMARY;
extern juce::Colour APP_COLOR_TEXT_MUTED;
extern juce::Colour APP_COLOR_PITCH_CURVE;
extern juce::Colour APP_COLOR_NOTE_NORMAL;
extern juce::Colour APP_COLOR_NOTE_SELECTED;
extern juce::Colour APP_COLOR_NOTE_HOVER;
extern juce::Colour APP_COLOR_PRIMARY;
extern juce::Colour APP_COLOR_PRIMARY_GLOW;
extern juce::Colour APP_COLOR_ACCENT_INK;
extern juce::Colour APP_COLOR_SECONDARY;
extern juce::Colour APP_COLOR_WAVEFORM;
extern juce::Colour APP_COLOR_KNOB_SHADOW;
extern juce::Colour APP_COLOR_ALERT_WARNING;
extern juce::Colour APP_COLOR_ALERT_ERROR;
extern juce::Colour APP_COLOR_OVERLAY_DIM;
extern juce::Colour APP_COLOR_OVERLAY_SHADOW;
extern juce::Colour APP_COLOR_SELECTION_OVERLAY;
extern juce::Colour APP_COLOR_SELECTION_HIGHLIGHT;
extern juce::Colour APP_COLOR_SELECTION_HIGHLIGHT_STRONG;
extern juce::Colour APP_COLOR_TITLEBAR_CLOSE_MAC;
extern juce::Colour APP_COLOR_TITLEBAR_MINIMIZE_MAC;
extern juce::Colour APP_COLOR_TITLEBAR_MAXIMIZE_MAC;
extern juce::Colour APP_COLOR_TITLEBAR_CLOSE_HOVER;

// â”€â”€ Melodyne-style editor chrome â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
// The rail and drawers that frame the canvas. Kept separate from the
// generic surfaces so the editor can read as one instrument without
// changing the look of dialogs and settings.
extern juce::Colour APP_COLOR_RAIL;
extern juce::Colour APP_COLOR_RAIL_ACTIVE;
extern juce::Colour APP_COLOR_RAIL_ICON;
extern juce::Colour APP_COLOR_DRAWER;
extern juce::Colour APP_COLOR_DRAWER_HEADER;
extern juce::Colour APP_COLOR_CANVAS_ROW_WHITE;
extern juce::Colour APP_COLOR_CANVAS_ROW_BLACK;
extern juce::Colour APP_COLOR_NOTE_WAVE;
extern juce::Colour APP_COLOR_NOTE_IN_TUNE;
extern juce::Colour APP_COLOR_NOTE_OUT_OF_TUNE;
extern juce::Colour APP_COLOR_PLAYHEAD;
extern juce::Colour APP_COLOR_ACCENT_WARM;
extern juce::Colour APP_COLOR_ACCENT_SELECT;
extern juce::Colour APP_COLOR_TOOL_PILL;
extern juce::Colour APP_COLOR_TIMELINE_TEXT;
extern juce::Colour APP_COLOR_BUTTON;
extern juce::Colour APP_COLOR_BUTTON_ACTIVE;
extern juce::Colour APP_COLOR_MENU_HIGHLIGHT;
extern juce::Colour APP_COLOR_TOOLBAR;
extern juce::Colour APP_COLOR_TOOLBAR_INSET;
extern juce::Colour APP_COLOR_NOTE_BODY_CENTRE;
extern juce::Colour APP_COLOR_NOTE_BODY_SIDE;
extern juce::Colour APP_COLOR_NOTE_OUTLINE;
extern juce::Colour APP_COLOR_NOTE_HIGHLIGHT;

// Scrollbars â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
// One look for every scrollbar in the app: a dim grey rounded thumb over a
// recessed gutter. The piano-roll canvas set the look; styleCanvasScrollBar()
// is how everything else adopts it, so the side panel and the canvas cannot
// drift apart. The default JUCE renderer draws the thumb only - whoever hosts
// the bar fills APP_COLOR_SCROLLBAR_TRACK behind it.
extern juce::Colour APP_COLOR_SCROLLBAR_THUMB;
extern juce::Colour APP_COLOR_SCROLLBAR_TRACK;
constexpr int APP_SCROLLBAR_THICKNESS = 8;
// 0.6.7: one button geometry for every text/selector button in the app:
// rectangular with softly rounded corners (never a pill).
inline constexpr float APP_BUTTON_CORNER_RADIUS = 5.0f;
constexpr int APP_ACCENT_COUNT = 8;

void styleCanvasScrollBar(juce::ScrollBar& scrollBar);
void refreshCanvasScrollBar(juce::ScrollBar& scrollBar);
/** Applies refreshCanvasScrollBar to every existing ScrollBar below root. */
void refreshCanvasScrollBars(juce::Component& root);

// 0.6.8: theme grading. saturation, contrast and brightness are percentages in
// [-100, 100]; all zero returns @p colour unchanged. The result keeps alpha.
juce::Colour adjustThemeColour(juce::Colour colour, int saturation,
                              int contrast, int brightness);
// 0.6.12: returns a colour close to @p colour that reaches @p minContrast
// against @p background, mixing toward white or black as little as possible.
juce::Colour ensureReadableColour(juce::Colour colour, juce::Colour background,
                                  float minContrast, bool preferLighter = true);
// Icon/marker ink for the active tool on rail cells. Light theme uses the dark
// contrast ink; dark and grey themes use the light accent glow.
juce::Colour activeIconInkColour();

// 0.6.4: runtime palette. themeMode 0 = dark, 1 = light; accentHue 0..7 =
// blue, orange, violet, pink, green, red, grey, gold. Rewrites the global
// colours above; callers repaint the editor afterwards. 0.6.8 adds the three
// live grading controls; the defaults preserve every base colour.
void applyUiTheme(int themeMode, int accentHue, int saturation = 0,
                  int contrast = 0, int brightness = 0);
int currentAccentHue();
int currentThemeMode();
// 0.6.7: the persisted hue ids stay stable. The picker shows them in
// chromatic order: grey, red, orange, gold, green, blue, violet, pink.
int accentHueForDisplaySlot(int slot);
juce::Colour accentSwatchColour(int hue);
