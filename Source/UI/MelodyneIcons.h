#pragma once

#include "../JuceHeader.h"

/** Vector icons for the Melodyne-style editor chrome.
 *
 * They are drawn as paths instead of bitmaps so the rail, the top bar and the
 * floating tool pill stay crisp at every scale and in every host zoom. The
 * set is intentionally small: it covers the Melodyne tool row and the SynthV
 * rail, nothing else.
 *
 * 0.3.12: any figure can be replaced by an editable SVG dropped into
 * Resources/images/ (see docs/iconos-svg.md for the file names). The built-in
 * paths stay as the fallback when the file is absent.
 */
enum class GuiIcon
{
    Notes,
    Engine,
    Tracks,
    Harmony,
    MidiGuide,
    Settings,
    MainTool,
    PitchTool,
    FormantTool,
    AmplitudeTool,
    SeparationTool,
    TimingTool,
    PanTool,
    ZoomTool,
    CurveNodesTool,
    PencilTool,
    EraserTool,
    PitchModulationTool,
    PitchTiltTool,
    SeparationSpaceTool,
    FadeInTool,
    FadeOutTool,
    Menu,
    Close,
    ChevronDown,
    Play,
    Stop,
    Loop,
    Undo,
    Redo,
    Record,
    Audition,
    ChevronLeft,
    ChevronRight
};

void drawGuiIcon(juce::Graphics& g, GuiIcon icon,
                 juce::Rectangle<float> bounds, juce::Colour colour,
                 float strokeWidth = 1.6f);

/** 0.3.9: cursor images for the piano roll. Each tool cursor is the standard
 *  arrow plus a badge with the same vector icon the toolbar draws, so the
 *  pointer and the toolbar can never drift apart. The stretch and transition
 *  cursors are the two contextual gestures (note borders and Bezier joins). */
juce::Image makeToolCursorImage(GuiIcon icon, int size = 32,
                                bool invertBadge = false);
juce::Image makeOutlinedToolCursorImage(GuiIcon icon, int size = 32);
juce::Image makeStretchCursorImage(int size = 32);
juce::Image makeTransitionCursorImage(int size = 32);
