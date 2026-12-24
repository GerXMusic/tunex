#pragma once

#include "../JuceHeader.h"
#include "GuiTypes.h"
#include "../Models/SynthesisEngineType.h"
#include "../Models/Note.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/Theme.h"
#include <functional>
#include <optional>
#include <vector>

/**
 * Engine drawer (gui-decision.md §2): the project engine is always editable,
 * the per-block engine only in Advanced. The row shows what the block really
 * renders with, including a D-129 refusal, so the picker never lies.
 */
class EnginePanel : public juce::Component, private juce::Timer
{
public:
    explicit EnginePanel(EditorUiMode mode = EditorUiMode::Basic);
    ~EnginePanel() override = default;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void refreshLocalisedText();
    void refreshTheme();

    void setEditorMode(EditorUiMode mode);
    void setSynthesisEngine(SynthesisEngineType engine);
    void setNoteEngine(std::optional<NoteEngine> engine);
    void setEngineEffective(SynthesisEngineType engine,
                            std::optional<NoteEngine> refused);
    void setAiResynthesisAvailable(bool available);
    void setDeviceOptions(const juce::StringArray& names, int selectedIndex);
    void setRenderStatusText(const juce::String& text);

    // D-267 (aviso de motor, sin dialogo modal): panel de texto del rail con
    // el numero y la lista de D-258. Vacio = no se pinta. V6: el tooltip lleva
    // el detalle largo (p. ej. los modelos GAME que faltan); vacio = sin tooltip.
    void setBlockNotice(const juce::String& text,
                        const juce::String& tooltip = {});
    juce::String getBlockNoticeText() const { return blockNotice.getText(); }
    bool isBlockNoticeVisible() const { return blockNotice.isVisible(); }

    // D-288: bloqueo del selector de motor mientras el transporte suena. El
    // aviso del rail dice por que, sin dialogo (D-263: un AlertWindow cerro
    // REAPER). Al desbloquear se restaura el aviso D-258 que hubiera.
    void setEngineEditingEnabled(bool enabled);
    bool isEngineEditingEnabled() const { return engineEditingEnabled; }

    // D-309: la fila de cada motor lleva un punto de su color. "Seguir global"
    // usa el color del motor global; el punto del radio queda neutro.
    std::optional<juce::Colour> getEngineRowColour(int row) const
    {
        return engineChoices.getRowColour(row);
    }
    std::optional<juce::Colour> getBlockRowColour(int row) const
    {
        return blockChoices.getRowColour(row);
    }
    // D-309: sin seleccion explicita el selector de bloque no responde y no
    // puede caer a "todas las notas".
    bool isBlockSelectorEnabled() const
    {
        return blockAvailable && engineEditingEnabled;
    }
    int getSelectedBlockRow() const { return blockChoices.getSelected(); }

    // Tarea 1 (2026-11-22): comprobacion del alineado del cajon. Devuelve los
    // rectangulos de todos los controles y si los rotulos van a la izquierda.
    juce::Array<juce::Rectangle<int>> getAlignedControlBounds() const;
    bool areHeadersLeftAligned() const;

    std::function<void(SynthesisEngineType)> onSynthesisEngineChanged;
    std::function<void(NoteEngine)> onNoteEngineChanged;
    std::function<void(int)> onDeviceChanged;
    std::function<std::optional<NoteEngine>()> getNoteEngine;

private:
    class ChoiceList final : public juce::Component
    {
    public:
        void setOptions(std::vector<juce::String> labels);
        void selectRow(int index, bool notify);
        void setRowEnabled(int index, bool enabled);
        // D-309: colour dot of a row (engine colour, or the global engine's
        // colour for "Seguir global"). Empty = the old neutral dot.
        void setRowColour(int index, std::optional<juce::Colour> colour);
        std::optional<juce::Colour> getRowColour(int index) const;
        // D-288: con el transporte sonando no se puede cambiar de motor (un
        // cambio es un re-render de todo el proyecto y publicaria una mezcla de
        // dos motores; medido en vivo: 10 notas en Pitchcore y el resto en
        // Vocoder). La fila se ve igual; solo deja de responder.
        void setInteractionEnabled(bool enabled) { interactionEnabled = enabled; }
        bool isInteractionEnabled() const { return interactionEnabled; }
        int getSelected() const { return selected; }
        int getPreferredHeight() const;
        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseMove(const juce::MouseEvent& e) override;
        void mouseExit(const juce::MouseEvent& e) override;
        std::function<void(int)> onChange;

    private:
        int rowAt(juce::Point<int> p) const;
        std::vector<juce::String> labels;
        std::vector<bool> rowEnabled;
        std::vector<std::optional<juce::Colour>> rowColours;
        int selected = -1;
        int hovered = -1;
        bool interactionEnabled = true;
    };

    class InfoButton final : public juce::Button
    {
    public:
        InfoButton() : juce::Button(juce::String())
        {
            setWantsKeyboardFocus(false);
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
        }
        void paintButton(juce::Graphics &g, bool over, bool down) override;
    };

    void timerCallback() override;
    void applyModeVisibility();
    void applyNotice();
    void applyEngineColours();

    EditorUiMode editorMode = EditorUiMode::Basic;
    bool aiAvailable = true;

    juce::Label engineTitle;
    InfoButton engineInfoButton;
    ChoiceList engineChoices;

    juce::Label blockTitle;
    InfoButton blockInfoButton;
    ChoiceList blockChoices;
    juce::Label blockStatus;

    juce::Label deviceTitle;
    juce::TextButton deviceButton;

    juce::Label blockNotice;

    juce::Rectangle<int> engineCard;
    juce::Rectangle<int> blockCard;
    juce::Rectangle<int> deviceRow;
    juce::Rectangle<int> noticeCard;
    juce::StringArray deviceNames;
    int deviceIndex = 0;
    juce::String renderStatus;
    bool hasDeviceRow = false;
    // D-288
    bool engineEditingEnabled = true;
    juce::String pendingBlockNotice;
    // D-309
    SynthesisEngineType globalEngine = SynthesisEngineType::Psola;
    bool blockAvailable = false;

    LocalisationWatcher languageWatcher{[this] {
        refreshLocalisedText();
        resized();
        repaint();
    }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EnginePanel)
};
