// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include "../JuceHeader.h"
#include "../Models/Project.h"
#include "../Utils/Core/Localization.h"
#include "Components/StyledWidgets.h"
#include "GuiTypes.h"
#include <array>
#include <functional>
#include <optional>

// Always-visible inspector on the left of the editor, laid out like the
// VariAudio section of Cubase's Sample Editor inspector: smart-control and
// pitch-snap menus, then the segment sliders (Correct Pitch, Flatten Curve,
// Pitch Drift, Shift Formant, Volume, Transition), then the editor scale
// (root and scale menus), then the harmony buttons. Scrolls vertically when the
// editor is shorter than the column.
class VariAudioInspector : public juce::Component, private juce::Timer
{
public:
    static constexpr int preferredWidth = 240;

    // Slider order matches PianoRollComponent::InspectorParam. D-308: Tilt is
    // the general layer; TiltLeft/TiltRight are the independent fine layers
    // for the left and right halves.
    enum class Param { CorrectPitch, FlattenCurve, PitchDrift, Formant, Volume, Transition, TiltLeft, TiltRight, Tilt };
    // VariAudio Pitch Snap Mode: Absolute / Relative / Off.
    enum class SnapMode { Absolute, Relative, Off };

    VariAudioInspector();
    ~VariAudioInspector() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    void refreshLocalisedText();
    /** Re-applies the palette to every inspector control after a theme change. */
    void refreshTheme();
    /** Re-reads snap state and slider values now (they are also polled). */
    void refresh() { refreshFromProject(); }
    /** True when that row is showing the mixed placeholder (N8, D-348). */
    bool isRowMixed(Param param) const;
    void setEditorMode(EditorUiMode mode);
    // Used by the top-bar global scale control; same path as the menus.
    void selectScaleRoot(int root) { applyScaleRoot(root); }
    void selectScaleMode(ScaleMode mode) { applyScaleMode(mode); }

    // Asked on every refresh; never cached (see HarmonyPanel).
    std::function<Project*()> getCurrentProject;
    std::function<void(SnapMode)> onSnapModeChanged;
    std::function<void(DragSnapMode)> onDragSnapModeChanged;
    std::function<void(bool)> onShowAllSmartControlsChanged;

    // Editor scale. The menus show the key the current region uses (the one
    // the harmony buttons and the piano roll follow). Picking a key in clip
    // view gives the region its own key; in track view a region that follows
    // the project key changes the project key, shared by every such region.
    // The "Use Project Key" switch makes the region follow it again.
    std::function<bool()> isProjectKeyScope;
    std::function<void()> onEditorScaleChanged;

    // Segment sliders. getParamValue returns nullopt when nothing can be
    // edited; getTargetCount says how many segments a slider will change and
    // whether they are the selection (true) or every segment (false).
    std::function<std::optional<float>(Param)> getParamValue;
    std::function<std::pair<int, bool>()> getTargetCount;
    // N8 (D-348): whether the target notes disagree on a value; a query into
    // the document, never cached here. N12 (D-354): the inspector no longer
    // counts items - its objective line is "{n} segment(s)", always.
    std::function<bool(Param)> getParamValueMixed;
    std::function<void(Param)> onParamEditBegin;
    std::function<void(float)> onParamEditValue;
    std::function<void()> onParamEditEnd;

    // Per-note engine (M2 paso 2, D-125). The value shown is the one the
    // selection will render with; a change that the silence rule refuses is
    // reported back by the owner, and this poll puts the menu where the audio
    // actually is.
    std::function<std::optional<NoteEngine>()> getNoteEngine;
    std::function<void(NoteEngine)> onNoteEngineChanged;
    // Macros (Melodyne's Correct Pitch / Quantize Time / Leveling row).
    std::function<void()> onCorrectPitchMacro;
    // M4 v1 (D-242): cuantizacion de tiempo con la fuerza elegida (0..100).
    // D-279: el menu de fuerza vive en MainComponent, para que el boton, el
    // menu contextual y el comando de teclado abran exactamente el mismo.
    std::function<void(juce::Component*)> onQuantizeTimeMenuRequested;
    std::function<void(juce::Component*)> onLevelingMenuRequested;
    // D-457: split the selected note(s) at the sibilant region, one undo.
    std::function<void()> onSeparateSibilantMacro;
    std::function<void()> onPitchCenterMacro;
    // M5 v1 (D-245): silenciar o reactivar las notas seleccionadas.
    std::function<void()> onMuteNotesMacro;
    // M5 v2 (D-299): eliminar las notas seleccionadas (deja silencio).
    std::function<void()> onDeleteNotesMacro;
    // Smart-control glue, moved from the note overlay to the inspector.
    std::function<bool(bool)> canGlueTarget;
    std::function<void(bool)> onGlueNoteMacro;

    // D-185: what the note renders with, and — when the last request was
    // refused by D-129 — what was asked. Transparency only; the rule does not
    // change here.
    struct EngineStatus {
        SynthesisEngineType effective = SynthesisEngineType::Psola;
        std::optional<NoteEngine> refusedRequest;
    };
    std::function<std::optional<EngineStatus>()> getEngineStatus;

private:
    class ComboLookAndFeel; // shrinks long scale names to fit the menu

    // Scrolled content; it paints the card backgrounds.
    class Content : public juce::Component
    {
    public:
        explicit Content(VariAudioInspector& o) : owner(o) {}
        void paint(juce::Graphics& g) override { owner.paintContent(g); }

    private:
        VariAudioInspector& owner;
    };

    // Cubase-style value row: caption left, value right, thin bar below.
    class ValueRow : public juce::Slider
    {
    public:
        ValueRow(Param param, double minimum, double maximum, double defaultValue,
                 double step);
        void paint(juce::Graphics& g) override;
        juce::String caption;
        const Param param;
        const double defaultValue;
        // N8 (D-348): the target notes disagree; paint inspector.mixed
        // instead of one note's value.
        bool mixed = false;
    };

    // A Melodyne control that exists in the layout but has no engine behind
    // it yet. It is visibly disabled instead of pretending to work.
    class DisabledRow : public juce::Component
    {
    public:
        void paint(juce::Graphics& g) override;
        juce::String caption;
        juce::String value { "-" };
    };

    void timerCallback() override;
    void refreshFromProject();
    void refreshEditorScale(Project* project);
    void applyScaleRoot(int root);
    void applyScaleMode(ScaleMode mode);
    void paintContent(juce::Graphics& g);
    void layoutContent(int width);
    int getContentHeight() const;
    int macrosCardHeight() const;
    void updateMacroVisibility();
    bool projectKeyScope() const { return isProjectKeyScope && isProjectKeyScope(); }
    static void showMenuValue(juce::ComboBox& box, int id, int& shownId);
    void setSnapModeInternal(SnapMode mode, bool notify);
    static juce::String formatValue(Param param, double value);

    // Outlives the menus that use it (declared first, destroyed last).
    std::unique_ptr<ComboLookAndFeel> comboLookAndFeel;
    juce::Viewport viewport;
    Content content{*this};

    juce::Label variAudioHeader;
    juce::Label smartControlsLabel;
    juce::ComboBox smartControlsBox;
    juce::Label snapModeLabel;
    juce::ComboBox snapModeBox;
    juce::Label engineLabel;
    juce::ComboBox engineBox;
    juce::Label engineStatusLabel; // D-185: effective engine and refusal cause
    juce::Label targetLabel;
    std::array<std::unique_ptr<ValueRow>, 9> rows;
    std::array<std::unique_ptr<DisabledRow>, 2> placeholderRows;
    juce::TextButton muteButton;
    juce::TextButton deleteButton;
    juce::TextButton glueLeftButton;
    juce::TextButton glueRightButton;
    juce::TextButton correctPitchButton;
    juce::TextButton quantizeButton;
    juce::TextButton separateSButton;
    juce::TextButton levelingButton;
    juce::Rectangle<int> macrosCardBounds;
    bool editingRow = false;
    EditorUiMode editorMode = EditorUiMode::Basic;
    bool absoluteSelected = true; // Absolute unless the user picks Relative
    bool rootLabelsSolfege = false;
    juce::Rectangle<int> variAudioCardBounds;
    juce::Rectangle<int> rowsBoxBounds;
    juce::Rectangle<int> placeholdersBox;

    juce::Label editorScaleHeader;
    StyledToggleButton useProjectKeyToggle;
    juce::ComboBox scaleRootBox;
    juce::ComboBox scaleModeBox;
    StyledToggleButton snapScaleToggle; // VariAudio "Snap Pitch Editing"
    juce::Rectangle<int> editorScaleCardBounds;
    // Menu ids last written by refresh. A menu showing anything else holds a
    // pick whose (asynchronous) onChange has not run yet; refresh must not
    // overwrite it, or onChange would read the old value back.
    int shownSnapModeId = 0;
    int shownEngineId = 0;
    int shownRootId = 0;
    int shownModeId = 0;

    LocalisationWatcher languageWatcher{[this] { refreshLocalisedText(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VariAudioInspector)
};
