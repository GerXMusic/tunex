#include "MelodyneIcons.h"
#include "../Utils/UI/SvgUtils.h"
#include "BinaryData.h"

#include <map>
#include <set>

namespace
{
juce::Path arrowCursorPath()
{
    juce::Path p;
    p.startNewSubPath(0.0f, 0.0f);
    p.lineTo(0.0f, 0.72f);
    p.lineTo(0.18f, 0.56f);
    p.lineTo(0.33f, 0.92f);
    p.lineTo(0.47f, 0.86f);
    p.lineTo(0.32f, 0.51f);
    p.lineTo(0.52f, 0.50f);
    p.closeSubPath();
    return p;
}

juce::Path handPath(const juce::Rectangle<float>& box)
{
    // 0.3.11: a palm with four fingers and a thumb, the Mano tool.
    const float w = box.getWidth();
    const float h = box.getHeight();
    const auto rect = [&](float x, float y, float rw, float rh) {
        return juce::Rectangle<float>(box.getX() + x * w, box.getY() + y * h,
                                      rw * w, rh * h);
    };
    juce::Path p;
    p.addRoundedRectangle(rect(0.28f, 0.48f, 0.52f, 0.42f), 0.10f * w);
    p.addRoundedRectangle(rect(0.31f, 0.22f, 0.10f, 0.40f), 0.05f * w);
    p.addRoundedRectangle(rect(0.43f, 0.15f, 0.10f, 0.47f), 0.05f * w);
    p.addRoundedRectangle(rect(0.55f, 0.19f, 0.10f, 0.43f), 0.05f * w);
    p.addRoundedRectangle(rect(0.67f, 0.27f, 0.10f, 0.35f), 0.05f * w);
    juce::Path thumb;
    const auto tr = rect(0.12f, 0.42f, 0.16f, 0.36f);
    thumb.addRoundedRectangle(tr, 0.08f * w);
    thumb.applyTransform(juce::AffineTransform::rotation(
        -0.85f, tr.getCentreX(), tr.getCentreY()));
    p.addPath(thumb);
    return p;
}

juce::Path gearPath()
{
    juce::Path p;
    const float cx = 0.5f, cy = 0.5f;
    const float outer = 0.42f, inner = 0.30f;
    constexpr int teeth = 8;
    for (int i = 0; i < teeth * 2; ++i)
    {
        const float angle = juce::MathConstants<float>::twoPi *
                            static_cast<float>(i) / static_cast<float>(teeth * 2);
        const float radius = (i % 2 == 0) ? outer : inner;
        const float x = cx + std::cos(angle) * radius;
        const float y = cy + std::sin(angle) * radius;
        if (i == 0)
            p.startNewSubPath(x, y);
        else
            p.lineTo(x, y);
    }
    p.closeSubPath();
    p.addEllipse(cx - 0.13f, cy - 0.13f, 0.26f, 0.26f);
    return p;
}
} // namespace

namespace
{
// 0.3.12: optional SVG overrides, one file per icon in Resources/images/.
//
// If Resources/images/<name>.svg exists it is embedded by juce_add_binary_data
// and replaces the built-in vector figure everywhere: fixed bar, floating
// card, tool pill, side rail and every tool cursor (the cursor badge reuses
// this same draw). Without the file the code-drawn path below is used, so the
// build never depends on the art being present.
//
// The strings are the identifiers BinaryData generates, not the file names:
// juce_add_binary_data keeps [A-Za-z0-9_], turns '.' into '_' and DROPS '-' and
// spaces. That is why every file below uses underscores (pitch_tool.svg ->
// pitch_tool_svg) and the 'midiguide_svg' spelling has no dash.
struct SvgIconResource
{
    GuiIcon icon;
    const char* resourceName;
};

const SvgIconResource kSvgIconResources[] = {
    {GuiIcon::Notes, "notes_svg"},
    {GuiIcon::Engine, "engine_svg"},
    {GuiIcon::Tracks, "tracks_svg"},
    {GuiIcon::Harmony, "harmony_svg"},
    {GuiIcon::MidiGuide, "midiguide_svg"},
    {GuiIcon::Settings, "settings_svg"},
    {GuiIcon::MainTool, "main_tool_svg"},
    {GuiIcon::PitchTool, "pitch_tool_svg"},
    {GuiIcon::FormantTool, "formant_tool_svg"},
    {GuiIcon::AmplitudeTool, "amplitude_tool_svg"},
    {GuiIcon::SeparationTool, "separation_tool_svg"},
    {GuiIcon::TimingTool, "timing_tool_svg"},
    {GuiIcon::PanTool, "pan_tool_svg"},
    {GuiIcon::ZoomTool, "zoom_tool_svg"},
    {GuiIcon::CurveNodesTool, "curve_nodes_svg"},
    {GuiIcon::PencilTool, "pencil_tool_svg"},
    {GuiIcon::EraserTool, "eraser_tool_svg"},
    {GuiIcon::PitchModulationTool, "pitch_modulation_svg"},
    {GuiIcon::PitchTiltTool, "pitch_tilt_svg"},
    {GuiIcon::SeparationSpaceTool, "separation_space_svg"},
    {GuiIcon::FadeInTool, "fade_in_tool_svg"},
    {GuiIcon::FadeOutTool, "fade_out_tool_svg"},
    {GuiIcon::Menu, "menu_svg"},
    {GuiIcon::Close, "close_svg"},
    {GuiIcon::ChevronDown, "chevron_down_svg"},
    {GuiIcon::ChevronLeft, "chevron_left_svg"},
    {GuiIcon::ChevronRight, "chevron_right_svg"},
    {GuiIcon::Play, "play_svg"},
    {GuiIcon::Stop, "stop_svg"},
    {GuiIcon::Loop, "loop_svg"},
    {GuiIcon::Undo, "undo_svg"},
    {GuiIcon::Redo, "redo_svg"},
    {GuiIcon::Record, "record_svg"},
    {GuiIcon::Audition, "audition_svg"},
};

// Parsed and tinted per (icon, colour). Theme colours are a tiny fixed set, so
// the map stays small; parsing an SVG on every repaint would not.
struct SvgIconKey
{
    int icon;
    juce::uint32 argb;

    bool operator<(const SvgIconKey& other) const
    {
        if (icon != other.icon)
            return icon < other.icon;
        return argb < other.argb;
    }
};

const juce::Drawable* findSvgIcon(GuiIcon icon, juce::Colour colour)
{
    static std::map<SvgIconKey, std::unique_ptr<juce::Drawable>> cache;
    static std::set<int> unavailable;

    const int iconId = static_cast<int>(icon);
    if (unavailable.count(iconId) != 0)
        return nullptr;

    const SvgIconKey key{iconId, colour.getARGB()};
    if (const auto found = cache.find(key); found != cache.end())
        return found->second.get();

    const char* resourceName = nullptr;
    for (const auto& entry : kSvgIconResources)
    {
        if (entry.icon == icon)
        {
            resourceName = entry.resourceName;
            break;
        }
    }
    if (resourceName == nullptr)
        return nullptr;

    int size = 0;
    const char* data = BinaryData::getNamedResource(resourceName, size);
    auto drawable = (data != nullptr && size > 0)
                        ? SvgUtils::loadSvg(data, size, colour)
                        : nullptr;
    if (drawable == nullptr)
    {
        // Remember the miss so a repaint never re-hashes and re-parses.
        unavailable.insert(iconId);
        return nullptr;
    }

    auto* raw = drawable.get();
    cache.emplace(key, std::move(drawable));
    return raw;
}
} // namespace

void drawGuiIcon(juce::Graphics& g, GuiIcon icon, juce::Rectangle<float> bounds,
                 juce::Colour colour, float strokeWidth)
{
    // 0.3.12: an editable SVG in Resources/images/<name>.svg wins over the
    // built-in path. Same square box for both, so layout never shifts.
    if (const auto* svg = findSvgIcon(icon, colour))
    {
        svg->drawWithin(g, bounds, juce::RectanglePlacement::centred, 1.0f);
        return;
    }

    const auto box = bounds.reduced(0.5f);
    const float w = box.getWidth();
    const float h = box.getHeight();
    const auto at = [&](float x, float y)
    { return juce::Point<float>(box.getX() + x * w, box.getY() + y * h); };

    g.setColour(colour);
    juce::PathStrokeType stroke(strokeWidth, juce::PathStrokeType::curved,
                                juce::PathStrokeType::rounded);

    switch (icon)
    {
    case GuiIcon::Notes:
    {
        // Three sliders: the note inspector.
        for (int i = 0; i < 3; ++i)
        {
            const float y = 0.24f + static_cast<float>(i) * 0.26f;
            g.drawLine({ at(0.12f, y), at(0.88f, y) }, strokeWidth);
            g.fillEllipse(juce::Rectangle<float>(0.0f, 0.0f, 0.15f, 0.15f)
                              .withCentre(at(i == 1 ? 0.62f : 0.34f, y)));
        }
        break;
    }
    case GuiIcon::Engine:
    {
        auto chip = juce::Rectangle<float>(0.26f, 0.24f, 0.48f, 0.52f);
        chip = { box.getX() + chip.getX() * w, box.getY() + chip.getY() * h,
                 chip.getWidth() * w, chip.getHeight() * h };
        g.drawRoundedRectangle(chip, 2.0f, strokeWidth);
        for (int i = 0; i < 3; ++i)
        {
            const float y = 0.34f + static_cast<float>(i) * 0.16f;
            g.drawLine({ at(0.12f, y), at(0.26f, y) }, strokeWidth);
            g.drawLine({ at(0.74f, y), at(0.88f, y) }, strokeWidth);
        }
        g.fillEllipse(juce::Rectangle<float>(0.0f, 0.0f, 0.10f, 0.10f)
                          .withCentre(at(0.5f, 0.5f)));
        break;
    }
    case GuiIcon::Tracks:
    {
        for (int i = 0; i < 3; ++i)
        {
            const float y = 0.20f + static_cast<float>(i) * 0.26f;
            juce::Path layer;
            layer.startNewSubPath(at(0.14f, y + 0.10f));
            layer.lineTo(at(0.50f, y - 0.04f));
            layer.lineTo(at(0.86f, y + 0.10f));
            layer.lineTo(at(0.50f, y + 0.24f));
            layer.closeSubPath();
            g.strokePath(layer, stroke);
        }
        break;
    }
    case GuiIcon::Harmony:
    {
        // Quarter-note glyph centred in the icon box. The old path started at
        // x = 0.46 and ran to 0.88, so the whole icon read shifted right.
        g.drawLine({ at(0.52f, 0.12f), at(0.52f, 0.72f) }, strokeWidth * 1.4f);
        g.drawLine({ at(0.52f, 0.12f), at(0.76f, 0.18f) }, strokeWidth * 1.4f);
        g.fillEllipse(juce::Rectangle<float>(0.0f, 0.0f, 0.24f * w, 0.18f * h)
                          .withCentre(at(0.40f, 0.76f)));
        g.fillEllipse(juce::Rectangle<float>(0.0f, 0.0f, 0.15f * w, 0.15f * h)
                          .withCentre(at(0.66f, 0.70f)));
        break;
    }
    case GuiIcon::MidiGuide:
    {
        juce::Path doc;
        doc.startNewSubPath(at(0.24f, 0.10f));
        doc.lineTo(at(0.66f, 0.10f));
        doc.lineTo(at(0.80f, 0.24f));
        doc.lineTo(at(0.80f, 0.90f));
        doc.lineTo(at(0.24f, 0.90f));
        doc.closeSubPath();
        g.strokePath(doc, stroke);
        g.drawLine({ at(0.34f, 0.42f), at(0.70f, 0.42f) }, strokeWidth);
        g.drawLine({ at(0.34f, 0.56f), at(0.70f, 0.56f) }, strokeWidth);
        g.drawLine({ at(0.34f, 0.70f), at(0.58f, 0.70f) }, strokeWidth);
        break;
    }
    case GuiIcon::Settings:
    {
        auto gear = gearPath();
        gear.applyTransform(juce::AffineTransform::scale(w, h)
                                .translated(box.getX(), box.getY()));
        g.strokePath(gear, stroke);
        break;
    }
    case GuiIcon::MainTool:
    {
        auto p = arrowCursorPath();
        p.applyTransform(juce::AffineTransform::scale(w * 1.25f, h * 1.10f)
                             .translated(box.getX() + w * 0.12f, box.getY() + h * 0.05f));
        g.fillPath(p);
        break;
    }
    case GuiIcon::PitchTool:
    {
        // 0.3.11: vertical double arrow, the stretch figure without the bars.
        juce::Path p;
        p.startNewSubPath(at(0.50f, 0.12f));
        p.lineTo(at(0.50f, 0.88f));
        p.startNewSubPath(at(0.50f, 0.12f));
        p.lineTo(at(0.35f, 0.27f));
        p.startNewSubPath(at(0.50f, 0.12f));
        p.lineTo(at(0.65f, 0.27f));
        p.startNewSubPath(at(0.50f, 0.88f));
        p.lineTo(at(0.35f, 0.73f));
        p.startNewSubPath(at(0.50f, 0.88f));
        p.lineTo(at(0.65f, 0.73f));
        g.strokePath(p, juce::PathStrokeType(strokeWidth * 1.2f,
                                             juce::PathStrokeType::curved,
                                             juce::PathStrokeType::rounded));
        break;
    }
    case GuiIcon::FormantTool:
    {
        const float heights[] = {0.52f, 0.86f, 0.42f};
        for (int i = 0; i < 3; ++i)
        {
            const float x = 0.24f + static_cast<float>(i) * 0.24f;
            const float hh = heights[i];
            juce::Rectangle<float> bar(box.getX() + x * w - 1.6f,
                                       box.getY() + (0.5f - hh * 0.5f) * h,
                                       3.2f, hh * h);
            g.fillRoundedRectangle(bar, 1.6f);
        }
        g.fillEllipse(juce::Rectangle<float>(0.0f, 0.0f, 0.12f * w, 0.12f * w)
                          .withCentre(at(0.5f, 0.90f)));
        break;
    }
    case GuiIcon::AmplitudeTool:
    {
        // 0.3.11: the stretch figure, vertical: two note borders and the
        // vertical double arrow between them.
        g.drawLine({ at(0.28f, 0.16f), at(0.72f, 0.16f) }, strokeWidth);
        g.drawLine({ at(0.28f, 0.84f), at(0.72f, 0.84f) }, strokeWidth);
        juce::Path arrow;
        arrow.startNewSubPath(at(0.50f, 0.22f));
        arrow.lineTo(at(0.50f, 0.78f));
        arrow.startNewSubPath(at(0.50f, 0.22f));
        arrow.lineTo(at(0.37f, 0.37f));
        arrow.startNewSubPath(at(0.50f, 0.22f));
        arrow.lineTo(at(0.63f, 0.37f));
        arrow.startNewSubPath(at(0.50f, 0.78f));
        arrow.lineTo(at(0.37f, 0.63f));
        arrow.startNewSubPath(at(0.50f, 0.78f));
        arrow.lineTo(at(0.63f, 0.63f));
        g.strokePath(arrow, juce::PathStrokeType(strokeWidth * 1.2f,
                                                  juce::PathStrokeType::curved,
                                                  juce::PathStrokeType::rounded));
        break;
    }
    case GuiIcon::SeparationTool:
    {
        // 0.3.11: scissors for the fixed and floating bars (the cursor keeps
        // its current cut figure).
        g.drawLine({ at(0.18f, 0.12f), at(0.68f, 0.54f) }, strokeWidth);
        g.drawLine({ at(0.82f, 0.12f), at(0.32f, 0.54f) }, strokeWidth);
        g.drawLine({ at(0.68f, 0.54f), at(0.78f, 0.76f) }, strokeWidth);
        g.drawLine({ at(0.32f, 0.54f), at(0.22f, 0.76f) }, strokeWidth);
        g.drawEllipse(juce::Rectangle<float>(0.0f, 0.0f, 0.15f * w, 0.15f * h)
                          .withCentre(at(0.80f, 0.84f)),
                      strokeWidth);
        g.drawEllipse(juce::Rectangle<float>(0.0f, 0.0f, 0.15f * w, 0.15f * h)
                          .withCentre(at(0.20f, 0.84f)),
                      strokeWidth);
        break;
    }
    case GuiIcon::TimingTool:
    {
        g.drawLine({ at(0.22f, 0.14f), at(0.22f, 0.86f) }, strokeWidth);
        g.drawLine({ at(0.78f, 0.14f), at(0.78f, 0.86f) }, strokeWidth);
        g.drawLine({ at(0.22f, 0.50f), at(0.48f, 0.50f) }, strokeWidth);
        g.drawLine({ at(0.52f, 0.50f), at(0.78f, 0.50f) }, strokeWidth);
        g.fillEllipse(juce::Rectangle<float>(0.0f, 0.0f, 0.14f, 0.14f)
                          .withCentre(at(0.50f, 0.50f)));
        break;
    }
    case GuiIcon::PanTool:
    {
        // 0.3.11: a hand (the Mano tool), not the old four-way cross.
        g.fillPath(handPath(box));
        break;
    }
    case GuiIcon::ZoomTool:
    {
        // 0.3.11: the plain white magnifier (the same figure as the Ctrl
        // cursor), without the old plus inside the lens.
        g.drawEllipse(juce::Rectangle<float>(0.0f, 0.0f, 0.58f * w, 0.58f * h)
                          .withCentre(at(0.42f, 0.42f)),
                      strokeWidth);
        g.drawLine({ at(0.66f, 0.68f), at(0.88f, 0.90f) }, strokeWidth * 1.5f);
        break;
    }
    case GuiIcon::CurveNodesTool:
    {
        // The node editor: a polyline with its draggable points.
        juce::Path p;
        p.startNewSubPath(at(0.12f, 0.72f));
        p.lineTo(at(0.38f, 0.34f));
        p.lineTo(at(0.62f, 0.58f));
        p.lineTo(at(0.88f, 0.22f));
        g.strokePath(p, juce::PathStrokeType(strokeWidth));
        const juce::Point<float> nodes[] = {at(0.12f, 0.72f), at(0.38f, 0.34f),
                                            at(0.62f, 0.58f), at(0.88f, 0.22f)};
        for (const auto &node : nodes)
            g.fillEllipse(juce::Rectangle<float>(0.0f, 0.0f, 0.16f * w, 0.16f * w)
                              .withCentre(node));
        break;
    }
    case GuiIcon::PencilTool:
    {
        juce::Path body;
        body.startNewSubPath(at(0.22f, 0.78f));
        body.lineTo(at(0.30f, 0.60f));
        body.lineTo(at(0.72f, 0.18f));
        body.lineTo(at(0.86f, 0.32f));
        body.lineTo(at(0.44f, 0.74f));
        body.closeSubPath();
        g.strokePath(body, juce::PathStrokeType(strokeWidth));
        g.drawLine({ at(0.30f, 0.60f), at(0.44f, 0.74f) }, strokeWidth);
        break;
    }
    case GuiIcon::EraserTool:
    {
        // A tilted eraser block with its rubbing edge.
        juce::Path body;
        body.startNewSubPath(at(0.24f, 0.62f));
        body.lineTo(at(0.62f, 0.24f));
        body.lineTo(at(0.80f, 0.42f));
        body.lineTo(at(0.42f, 0.80f));
        body.closeSubPath();
        g.strokePath(body, juce::PathStrokeType(strokeWidth));
        g.drawLine({ at(0.24f, 0.62f), at(0.42f, 0.80f) }, strokeWidth);
        g.drawLine({ at(0.36f, 0.50f), at(0.54f, 0.68f) }, strokeWidth);
        break;
    }
    case GuiIcon::PitchModulationTool:
    {
        // 0.3.11: the wave plus a vertical stretch arrow on its right.
        juce::Path wave;
        wave.startNewSubPath(at(0.06f, 0.50f));
        wave.cubicTo(at(0.14f, 0.20f), at(0.26f, 0.20f), at(0.36f, 0.50f));
        wave.cubicTo(at(0.46f, 0.80f), at(0.56f, 0.80f), at(0.64f, 0.50f));
        g.strokePath(wave, juce::PathStrokeType(strokeWidth,
                                                juce::PathStrokeType::curved,
                                                juce::PathStrokeType::rounded));
        juce::Path arrow;
        arrow.startNewSubPath(at(0.86f, 0.14f));
        arrow.lineTo(at(0.86f, 0.86f));
        arrow.startNewSubPath(at(0.86f, 0.14f));
        arrow.lineTo(at(0.76f, 0.26f));
        arrow.startNewSubPath(at(0.86f, 0.14f));
        arrow.lineTo(at(0.96f, 0.26f));
        arrow.startNewSubPath(at(0.86f, 0.86f));
        arrow.lineTo(at(0.76f, 0.74f));
        arrow.startNewSubPath(at(0.86f, 0.86f));
        arrow.lineTo(at(0.96f, 0.74f));
        g.strokePath(arrow, stroke);
        break;
    }
    case GuiIcon::PitchTiltTool:
    {
        // 0.3.11: a Bezier at roughly 30 degrees plus the vertical arrow.
        juce::Path curve;
        curve.startNewSubPath(at(0.06f, 0.72f));
        curve.cubicTo(at(0.24f, 0.62f), at(0.44f, 0.46f), at(0.64f, 0.36f));
        g.strokePath(curve, juce::PathStrokeType(strokeWidth,
                                                 juce::PathStrokeType::curved,
                                                 juce::PathStrokeType::rounded));
        juce::Path arrow;
        arrow.startNewSubPath(at(0.84f, 0.14f));
        arrow.lineTo(at(0.84f, 0.86f));
        arrow.startNewSubPath(at(0.84f, 0.14f));
        arrow.lineTo(at(0.74f, 0.26f));
        arrow.startNewSubPath(at(0.84f, 0.14f));
        arrow.lineTo(at(0.94f, 0.26f));
        arrow.startNewSubPath(at(0.84f, 0.86f));
        arrow.lineTo(at(0.74f, 0.74f));
        arrow.startNewSubPath(at(0.84f, 0.86f));
        arrow.lineTo(at(0.94f, 0.74f));
        g.strokePath(arrow, stroke);
        break;
    }
    case GuiIcon::SeparationSpaceTool:
    {
        // V6 (0.3.7): ][ - two brackets back to back, the open gap between
        // them. The normal Separation keeps its scissors icon.
        g.drawLine({ at(0.40f, 0.18f), at(0.40f, 0.82f) }, strokeWidth);
        g.drawLine({ at(0.40f, 0.18f), at(0.26f, 0.18f) }, strokeWidth);
        g.drawLine({ at(0.40f, 0.82f), at(0.26f, 0.82f) }, strokeWidth);
        g.drawLine({ at(0.60f, 0.18f), at(0.60f, 0.82f) }, strokeWidth);
        g.drawLine({ at(0.60f, 0.18f), at(0.74f, 0.18f) }, strokeWidth);
        g.drawLine({ at(0.60f, 0.82f), at(0.74f, 0.82f) }, strokeWidth);
        break;
    }
    case GuiIcon::FadeInTool:
    {
        // 0.3.12: a ramp that rises (fade in). The baseline and the two end
        // posts make the direction readable even at cursor size.
        g.drawLine({ at(0.18f, 0.82f), at(0.82f, 0.82f) },
                   strokeWidth * 0.9f);
        g.drawLine({ at(0.18f, 0.82f), at(0.18f, 0.66f) }, strokeWidth);
        g.drawLine({ at(0.82f, 0.82f), at(0.82f, 0.18f) }, strokeWidth);
        juce::Path ramp;
        ramp.startNewSubPath(at(0.18f, 0.76f));
        ramp.lineTo(at(0.82f, 0.24f));
        g.strokePath(ramp, juce::PathStrokeType(strokeWidth * 1.15f,
                                                juce::PathStrokeType::curved,
                                                juce::PathStrokeType::rounded));
        break;
    }
    case GuiIcon::FadeOutTool:
    {
        // 0.3.12: the same ramp falling (fade out).
        g.drawLine({ at(0.18f, 0.82f), at(0.82f, 0.82f) },
                   strokeWidth * 0.9f);
        g.drawLine({ at(0.18f, 0.82f), at(0.18f, 0.18f) }, strokeWidth);
        g.drawLine({ at(0.82f, 0.82f), at(0.82f, 0.66f) }, strokeWidth);
        juce::Path ramp;
        ramp.startNewSubPath(at(0.18f, 0.24f));
        ramp.lineTo(at(0.82f, 0.76f));
        g.strokePath(ramp, juce::PathStrokeType(strokeWidth * 1.15f,
                                                juce::PathStrokeType::curved,
                                                juce::PathStrokeType::rounded));
        break;
    }
    case GuiIcon::Menu:
    {
        for (int i = 0; i < 3; ++i)
            g.fillEllipse(juce::Rectangle<float>(0.0f, 0.0f, 0.11f * w, 0.11f * w)
                              .withCentre(at(0.5f, 0.30f + 0.20f * static_cast<float>(i))));
        break;
    }
    case GuiIcon::Close:
        g.drawLine({ at(0.24f, 0.24f), at(0.76f, 0.76f) }, strokeWidth);
        g.drawLine({ at(0.76f, 0.24f), at(0.24f, 0.76f) }, strokeWidth);
        break;
    case GuiIcon::ChevronDown:
    {
        juce::Path p;
        p.startNewSubPath(at(0.28f, 0.40f));
        p.lineTo(at(0.50f, 0.62f));
        p.lineTo(at(0.72f, 0.40f));
        g.strokePath(p, stroke);
        break;
    }
    case GuiIcon::ChevronLeft:
    {
        juce::Path p;
        p.startNewSubPath(at(0.60f, 0.24f));
        p.lineTo(at(0.38f, 0.50f));
        p.lineTo(at(0.60f, 0.76f));
        g.strokePath(p, stroke);
        break;
    }
    case GuiIcon::ChevronRight:
    {
        juce::Path p;
        p.startNewSubPath(at(0.40f, 0.24f));
        p.lineTo(at(0.62f, 0.50f));
        p.lineTo(at(0.40f, 0.76f));
        g.strokePath(p, stroke);
        break;
    }
    case GuiIcon::Play:
    {
        juce::Path p;
        p.startNewSubPath(at(0.34f, 0.20f));
        p.lineTo(at(0.78f, 0.50f));
        p.lineTo(at(0.34f, 0.80f));
        p.closeSubPath();
        g.fillPath(p);
        break;
    }
    case GuiIcon::Stop:
        g.fillRect(juce::Rectangle<float>(box.getX() + 0.30f * w,
                                          box.getY() + 0.30f * h,
                                          0.40f * w, 0.40f * h));
        break;
    case GuiIcon::Loop:
    {
        juce::Path p;
        p.addRoundedRectangle(box.getX() + 0.18f * w, box.getY() + 0.24f * h,
                              0.64f * w, 0.52f * h, 0.12f * w);
        g.strokePath(p, stroke);
        juce::Path arrow;
        arrow.startNewSubPath(at(0.62f, 0.16f));
        arrow.lineTo(at(0.76f, 0.28f));
        arrow.lineTo(at(0.62f, 0.40f));
        g.strokePath(arrow, stroke);
        break;
    }
    case GuiIcon::Undo:
    {
        juce::Path p;
        p.startNewSubPath(at(0.30f, 0.38f));
        p.lineTo(at(0.18f, 0.50f));
        p.lineTo(at(0.30f, 0.62f));
        g.strokePath(p, stroke);
        juce::Path curve;
        curve.startNewSubPath(at(0.20f, 0.50f));
        curve.cubicTo(at(0.50f, 0.50f), at(0.72f, 0.42f), at(0.80f, 0.70f));
        g.strokePath(curve, stroke);
        break;
    }
    case GuiIcon::Redo:
    {
        juce::Path p;
        p.startNewSubPath(at(0.70f, 0.38f));
        p.lineTo(at(0.82f, 0.50f));
        p.lineTo(at(0.70f, 0.62f));
        g.strokePath(p, stroke);
        juce::Path curve;
        curve.startNewSubPath(at(0.80f, 0.50f));
        curve.cubicTo(at(0.50f, 0.50f), at(0.28f, 0.42f), at(0.20f, 0.70f));
        g.strokePath(curve, stroke);
        break;
    }
    case GuiIcon::Record:
        g.fillEllipse(juce::Rectangle<float>(0.0f, 0.0f, 0.46f * w, 0.46f * w)
                          .withCentre(at(0.5f, 0.5f)));
        break;
    case GuiIcon::Audition:
    {
        juce::Path p;
        p.startNewSubPath(at(0.16f, 0.50f));
        p.lineTo(at(0.30f, 0.50f));
        p.lineTo(at(0.38f, 0.22f));
        p.lineTo(at(0.48f, 0.78f));
        p.lineTo(at(0.58f, 0.34f));
        p.lineTo(at(0.66f, 0.62f));
        p.lineTo(at(0.76f, 0.50f));
        p.lineTo(at(0.86f, 0.50f));
        g.strokePath(p, stroke);
        break;
    }
    }
}

namespace
{
void strokeOutlined(juce::Graphics& g, const juce::Path& path, float size,
                    float whiteWidth, float darkWidth = -1.0f)
{
    if (darkWidth <= 0.0f)
        darkWidth = size * 0.10f;
    g.setColour(juce::Colour(0xE6000000));
    g.strokePath(path, juce::PathStrokeType(darkWidth,
                                            juce::PathStrokeType::curved,
                                            juce::PathStrokeType::rounded));
    g.setColour(juce::Colours::white);
    g.strokePath(path, juce::PathStrokeType(whiteWidth,
                                            juce::PathStrokeType::curved,
                                            juce::PathStrokeType::rounded));
}
} // namespace

juce::Image makeToolCursorImage(GuiIcon icon, int size, bool invertBadge)
{
    size = juce::jmax(16, size);
    juce::Image image(juce::Image::ARGB, size, size, true);
    juce::Graphics g(image);
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);

    // The pointer itself: the same arrow the toolbar uses for Main, with a
    // dark halo so it reads over the bright waveform.
    auto arrow = arrowCursorPath();
    const float arrowScale = static_cast<float>(size) * 0.74f;
    arrow.applyTransform(juce::AffineTransform::scale(arrowScale)
                             .translated(1.0f, 1.0f));
    g.setColour(juce::Colour(0xE6000000));
    g.strokePath(arrow, juce::PathStrokeType(static_cast<float>(size) * 0.10f,
                                             juce::PathStrokeType::curved,
                                             juce::PathStrokeType::rounded));
    g.setColour(juce::Colours::white);
    g.fillPath(arrow);

    // Tool badge: the exact vector glyph the top bar and the floating card
    // draw, so the cursor and the active tool can never disagree.
    const float badge = static_cast<float>(size) * 0.50f;
    const juce::Rectangle<float> box(
        static_cast<float>(size) - badge - 1.0f,
        static_cast<float>(size) - badge - 1.0f, badge, badge);
    g.setColour(invertBadge ? juce::Colours::white
                            : juce::Colour(0xF0181B20));
    g.fillRoundedRectangle(box, badge * 0.24f);
    g.setColour(invertBadge ? juce::Colour(0x99000000)
                            : juce::Colours::white.withAlpha(0.55f));
    g.drawRoundedRectangle(box.reduced(0.5f), badge * 0.24f, 1.0f);
    if (icon == GuiIcon::FormantTool && invertBadge)
    {
        // 0.3.11: the Formant cursor is white-on-black inverted to black-on-
        // white and its three bars are wider (the toolbar icon stays as is).
        const auto inner = box.reduced(badge * 0.12f);
        const float barW = inner.getWidth() * 0.20f;
        const float heights[] = {0.52f, 0.86f, 0.42f};
        const float xs[] = {0.22f, 0.50f, 0.78f};
        g.setColour(juce::Colours::black);
        for (int i = 0; i < 3; ++i)
        {
            const float cx = inner.getX() + xs[i] * inner.getWidth();
            const float hh = heights[i] * inner.getHeight();
            g.fillRoundedRectangle(cx - barW * 0.5f,
                                   inner.getCentreY() - hh * 0.5f, barW, hh,
                                   barW * 0.5f);
        }
        const float dot = inner.getWidth() * 0.14f;
        g.fillEllipse(inner.getCentreX() - dot * 0.5f,
                      inner.getBottom() - dot * 0.9f, dot, dot);
    }
    else
    {
        drawGuiIcon(g, icon, box.reduced(badge * 0.16f),
                    invertBadge ? juce::Colours::black : juce::Colours::white,
                    juce::jmax(1.2f, static_cast<float>(size) * 0.05f));
    }
    return image;
}

juce::Image makeOutlinedToolCursorImage(GuiIcon icon, int size)
{
    // 0.3.11: a standalone white glyph with a dark halo for the tools whose
    // cursor is the figure itself (hand, magnifier, vertical arrows, wave,
    // tilt, amplitude). The icon box is large so the gesture reads at once.
    size = juce::jmax(16, size);
    juce::Image image(juce::Image::ARGB, size, size, true);
    juce::Graphics g(image);
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
    const float s = static_cast<float>(size);
    const auto box = juce::Rectangle<float>(s * 0.10f, s * 0.10f, s * 0.80f,
                                            s * 0.80f);
    const float offset = s * 0.045f;
    const float darkWidth = juce::jmax(2.8f, s * 0.105f);
    const float whiteWidth = juce::jmax(1.8f, s * 0.065f);
    g.setColour(juce::Colour(0xE6000000));
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
        {
            if (dx == 0 && dy == 0)
                continue;
            drawGuiIcon(g, icon,
                        box.translated(static_cast<float>(dx) * offset,
                                       static_cast<float>(dy) * offset),
                        juce::Colour(0xE6000000), darkWidth);
        }
    drawGuiIcon(g, icon, box, juce::Colours::white, whiteWidth);
    return image;
}

juce::Image makeStretchCursorImage(int size)
{
    size = juce::jmax(16, size);
    juce::Image image(juce::Image::ARGB, size, size, true);
    juce::Graphics g(image);
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);

    const float s = static_cast<float>(size);
    const float y = s * 0.5f;
    // 0.3.10: a little smaller and denser than 0.3.9.
    const float lx = s * 0.22f;
    const float rx = s * 0.78f;
    juce::Path glyph;
    const auto line = [&glyph](float x1, float y1, float x2, float y2) {
        glyph.startNewSubPath(x1, y1);
        glyph.lineTo(x2, y2);
    };
    // Two note borders and the horizontal double arrow between them.
    line(lx, s * 0.28f, lx, s * 0.72f);
    line(rx, s * 0.28f, rx, s * 0.72f);
    line(lx, y, rx, y);
    line(lx, y, lx + s * 0.10f, y - s * 0.085f);
    line(lx, y, lx + s * 0.10f, y + s * 0.085f);
    line(rx, y, rx - s * 0.10f, y - s * 0.085f);
    line(rx, y, rx - s * 0.10f, y + s * 0.085f);
    strokeOutlined(g, glyph, s, juce::jmax(1.7f, s * 0.065f),
                   juce::jmax(3.0f, s * 0.14f));
    return image;
}

juce::Image makeTransitionCursorImage(int size)
{
    size = juce::jmax(16, size);
    juce::Image image(juce::Image::ARGB, size, size, true);
    juce::Graphics g(image);
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);

    const float s = static_cast<float>(size);
    const float x = s * 0.42f;
    juce::Path glyph;
    const auto line = [&glyph](float x1, float y1, float x2, float y2) {
        glyph.startNewSubPath(x1, y1);
        glyph.lineTo(x2, y2);
    };
    // Vertical arrow: up grows the transition.
    line(x, s * 0.12f, x, s * 0.88f);
    line(x, s * 0.12f, x - s * 0.10f, s * 0.24f);
    line(x, s * 0.12f, x + s * 0.10f, s * 0.24f);
    line(x, s * 0.88f, x - s * 0.10f, s * 0.76f);
    line(x, s * 0.88f, x + s * 0.10f, s * 0.76f);
    // The Bezier it edits.
    glyph.startNewSubPath(s * 0.62f, s * 0.74f);
    glyph.cubicTo(s * 0.72f, s * 0.74f, s * 0.72f, s * 0.26f, s * 0.90f,
                  s * 0.26f);
    strokeOutlined(g, glyph, s, juce::jmax(1.3f, s * 0.045f));
    return image;
}
