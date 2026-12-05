#pragma once

#include "../JuceHeader.h"
#include "MelodyneIcons.h"
#include <array>

/** Basic / Advanced editor modes (gui-decision.md §1).
 *
 * Basic keeps the everyday Melodyne tools; Advanced adds the formant and
 * amplitude tools, the block engine selector and the analysis views. The
 * canvas is the same in both; only the surrounding controls change.
 */
enum class EditorUiMode
{
    Basic = 0,
    Advanced = 1
};

/** The tool catalog shared by the top bar and the floating menu.
 *
 * 0.3.0 (V2): the row is six GROUPS, in Melodyne's toolbox order. Groups with
 * more than one gesture keep their variants as sub-tools, opened from the
 * subsymbol (hover on the top bar, the second row of the floating card):
 *
 *   1 Mouse   (seleccion)        -> Mano, Lupa
 *   2 Pitch   (mover la altura)  -> Modulacion de afinacion, Inclinacion
 *   3 Curve   (curva de nodos)   -> Lapiz (visible, deshabilitado)
 *   4 Formant
 *   5 Amplitude
 *   6 Time    (retiming)         -> Separacion, Separacion con espacio
 *
 * The numeric values are private API (the popup encodes them as tool + 20);
 * use toolGroupIndexOf()/groupToolOf() instead of relying on their order.
 */
enum class EditorTool
{
    Main = 0,
    Pitch = 1,
    Formant = 2,
    Amplitude = 3,
    Timing = 4,
    Separation = 5,
    Pan = 6,
    Zoom = 7,
    PitchModulation = 8,
    PitchTilt = 9,
    CurveNodes = 10,
    Pencil = 11,
    SeparationWithSpace = 12,
    // 0.3.12: gain fades. One tool edits both sides: the border under the
    // pointer and the curve node select fade in or fade out. It lives in the
    // Amplitude group and is appended so the numeric value of every existing
    // tool and the popup encoding (tool + 20) do not change.
    Fade = 13
};

/** Popup choice encoding for tools: the floating card stores base + tool. */
constexpr int kEditorToolChoiceBase = 20;
constexpr int kEditorToolCount = 14; // EditorTool::Main .. Fade

/** True for every tool choice, not just the old 20..25 slice. */
inline bool isEditorToolChoice(int choice)
{
    return choice >= kEditorToolChoiceBase &&
           choice < kEditorToolChoiceBase + kEditorToolCount;
}

struct EditorToolGroup
{
    EditorTool tool;                       // the group's own tool (click)
    // Entries of the group row: the group's own tool FIRST, then its variants.
    // Both bars draw exactly this list, so the primary tool is always reachable
    // from the row and not only by clicking the group icon.
    std::array<EditorTool, 3> submenu{};
    int submenuCount = 0;
};

/** The six groups, in the order both bars draw them. */
inline const std::array<EditorToolGroup, 6> &editorToolGroups()
{
    static const std::array<EditorToolGroup, 6> groups{{
        {EditorTool::Main, {EditorTool::Main, EditorTool::Pan, EditorTool::Zoom}, 3},
        {EditorTool::Pitch,
         {EditorTool::Pitch, EditorTool::PitchModulation, EditorTool::PitchTilt}, 3},
        {EditorTool::CurveNodes,
         {EditorTool::CurveNodes, EditorTool::Pencil, EditorTool::CurveNodes}, 2},
        {EditorTool::Formant, {EditorTool::Formant, EditorTool::Formant, EditorTool::Formant}, 0},
        {EditorTool::Amplitude,
         {EditorTool::Amplitude, EditorTool::Fade, EditorTool::Fade}, 2},
        {EditorTool::Timing,
         {EditorTool::Timing, EditorTool::Separation, EditorTool::SeparationWithSpace}, 3},
    }};
    return groups;
}

/** The group a (sub)tool belongs to; the active highlight uses this. */
inline EditorTool groupToolOf(EditorTool tool)
{
    switch (tool)
    {
    case EditorTool::Pan:
    case EditorTool::Zoom:               return EditorTool::Main;
    case EditorTool::PitchModulation:
    case EditorTool::PitchTilt:          return EditorTool::Pitch;
    case EditorTool::Pencil:             return EditorTool::CurveNodes;
    case EditorTool::Separation:
    case EditorTool::SeparationWithSpace: return EditorTool::Timing;
    case EditorTool::Fade:               return EditorTool::Amplitude;
    default:                             return tool;
    }
}

/** Index in editorToolGroups(), or -1. */
inline int toolGroupIndexOf(EditorTool tool)
{
    const auto parent = groupToolOf(tool);
    const auto &groups = editorToolGroups();
    for (size_t i = 0; i < groups.size(); ++i)
        if (groups[i].tool == parent)
            return static_cast<int>(i);
    return -1;
}

inline GuiIcon iconForTool(EditorTool tool)
{
    switch (tool)
    {
    case EditorTool::Pitch:              return GuiIcon::PitchTool;
    case EditorTool::PitchModulation:    return GuiIcon::PitchModulationTool;
    case EditorTool::PitchTilt:          return GuiIcon::PitchTiltTool;
    case EditorTool::Formant:            return GuiIcon::FormantTool;
    case EditorTool::Amplitude:          return GuiIcon::AmplitudeTool;
    // The toolbar glyph is the rising ramp; the canvas cursor switches to the
    // falling ramp over the right border and over a fade-out node.
    case EditorTool::Fade:               return GuiIcon::FadeInTool;
    case EditorTool::Separation:         return GuiIcon::SeparationTool;
    case EditorTool::SeparationWithSpace: return GuiIcon::SeparationSpaceTool;
    case EditorTool::Timing:             return GuiIcon::TimingTool;
    case EditorTool::CurveNodes:         return GuiIcon::CurveNodesTool;
    case EditorTool::Pencil:             return GuiIcon::PencilTool;
    case EditorTool::Pan:                return GuiIcon::PanTool;
    case EditorTool::Zoom:               return GuiIcon::ZoomTool;
    case EditorTool::Main:
    default:                             return GuiIcon::MainTool;
    }
}

inline const char *toolLabelKey(EditorTool tool)
{
    switch (tool)
    {
    case EditorTool::Pitch:              return "tool.pitch";
    case EditorTool::PitchModulation:    return "tool.pitch_modulation";
    case EditorTool::PitchTilt:          return "tool.pitch_tilt";
    case EditorTool::Formant:            return "tool.formant";
    case EditorTool::Amplitude:          return "tool.amplitude";
    case EditorTool::Fade:               return "tool.fade";
    case EditorTool::Separation:         return "tool.separation";
    case EditorTool::SeparationWithSpace: return "tool.separation_space";
    case EditorTool::Timing:             return "tool.timing";
    case EditorTool::CurveNodes:         return "tool.curve_nodes";
    case EditorTool::Pencil:             return "tool.pencil";
    case EditorTool::Pan:                return "tool.pan";
    case EditorTool::Zoom:               return "tool.zoom";
    case EditorTool::Main:
    default:                             return "tool.main";
    }
}

/** F1..F6 map to the six groups' primary tools (Melodyne order).
 *
 *  Single source of truth for the command table and the tests, so the key and
 *  the tool cannot drift apart. Returns false for any other key.
 */
inline bool editorToolForFunctionKey(int keyCode, EditorTool &tool)
{
    // KeyPress::F1Key..F6Key are runtime constants in JUCE, not constexpr, so
    // this is an if-chain rather than a switch.
    if (keyCode == juce::KeyPress::F1Key) { tool = EditorTool::Main;       return true; }
    if (keyCode == juce::KeyPress::F2Key) { tool = EditorTool::Pitch;      return true; }
    if (keyCode == juce::KeyPress::F3Key) { tool = EditorTool::Formant;    return true; }
    if (keyCode == juce::KeyPress::F4Key) { tool = EditorTool::Amplitude;  return true; }
    if (keyCode == juce::KeyPress::F5Key) { tool = EditorTool::Timing;     return true; }
    if (keyCode == juce::KeyPress::F6Key) { tool = EditorTool::Separation; return true; }
    return false;
}

/** Tools that Basic hides (gui-decision.md §5). */
inline bool isAdvancedOnlyTool(EditorTool tool)
{
    return tool == EditorTool::Formant || tool == EditorTool::Amplitude ||
           tool == EditorTool::Fade;
}

/** Whether the tool's gesture is connected yet.
 *
 * 0.3.0 V2 wired Mouse, Mano, Lupa, Afinacion, Curva de nodos, Tiempo and
 * Separacion; V3 added Modulation/Tilt, Formant and Amplitude; V6 of 0.3.0
 * added Separation with space. 0.4.0 (V6) enables the manual Pencil: free-hand
 * painting with no inference, with the right-button eraser.
 */
inline bool isToolAvailable(EditorTool tool)
{
    switch (tool)
    {
    case EditorTool::Main:
    case EditorTool::Pan:
    case EditorTool::Zoom:
    case EditorTool::Pitch:
    case EditorTool::CurveNodes:
    // 0.4.0 (V6): manual free-hand pencil.
    case EditorTool::Pencil:
    case EditorTool::Timing:
    case EditorTool::Separation:
    // 0.3.0 (V6): Separation with space has its drag gesture.
    case EditorTool::SeparationWithSpace:
    // 0.3.0 (V3): the parameter tools now have their gesture.
    case EditorTool::Formant:
    case EditorTool::Amplitude:
    case EditorTool::PitchModulation:
    case EditorTool::PitchTilt:
    // 0.3.12: Fade has its lateral drag and its curve node.
    case EditorTool::Fade:
        return true;
    default:
        return false;
    }
}
