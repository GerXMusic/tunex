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
    SeparationWithSpace = 12
};

struct EditorToolGroup
{
    EditorTool tool;                       // the group's own tool (click)
    std::array<EditorTool, 3> submenu{};   // variants (0 = none)
    int submenuCount = 0;
};

/** The six groups, in the order both bars draw them. */
inline const std::array<EditorToolGroup, 6> &editorToolGroups()
{
    static const std::array<EditorToolGroup, 6> groups{{
        {EditorTool::Main, {EditorTool::Pan, EditorTool::Zoom, EditorTool::Main}, 2},
        {EditorTool::Pitch,
         {EditorTool::PitchModulation, EditorTool::PitchTilt, EditorTool::Pitch}, 2},
        {EditorTool::CurveNodes, {EditorTool::Pencil, EditorTool::CurveNodes, EditorTool::CurveNodes}, 1},
        {EditorTool::Formant, {EditorTool::Formant, EditorTool::Formant, EditorTool::Formant}, 0},
        {EditorTool::Amplitude, {EditorTool::Amplitude, EditorTool::Amplitude, EditorTool::Amplitude}, 0},
        {EditorTool::Timing,
         {EditorTool::Separation, EditorTool::SeparationWithSpace, EditorTool::Timing}, 2},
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

/** Tools that Basic hides (gui-decision.md §5). */
inline bool isAdvancedOnlyTool(EditorTool tool)
{
    return tool == EditorTool::Formant || tool == EditorTool::Amplitude;
}

/** Whether the tool's gesture is connected yet.
 *
 * 0.3.0 V2 wires Mouse, Mano, Lupa, Afinacion, Curva de nodos, Tiempo and
 * Separacion. Modulation/Tilt, Formant and Amplitude are wired in V3;
 * Separation with space in V6. The Pencil is 0.5.x and never activates on any
 * path: no inference decision exists yet.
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
    case EditorTool::Timing:
    case EditorTool::Separation:
    // 0.3.0 (V6): Separation with space has its drag gesture.
    case EditorTool::SeparationWithSpace:
    // 0.3.0 (V3): the parameter tools now have their gesture.
    case EditorTool::Formant:
    case EditorTool::Amplitude:
    case EditorTool::PitchModulation:
    case EditorTool::PitchTilt:
        return true;
    default:
        return false;
    }
}
