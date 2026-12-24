#include "EnginePanel.h"
#include "Components/AppFont.h"
#include "Components/DarkLookAndFeel.h"
#include "EngineColours.h"

namespace
{
constexpr int kPad = 12;
constexpr int kRowHeight = 34;
constexpr int kTitleHeight = 30;
constexpr int kHintHeight = 32;
constexpr int kCardPad = 10;

juce::String engineName(SynthesisEngineType engine)
{
    switch (engine)
    {
    case SynthesisEngineType::Vocoder:   return TR("inspector.engine_vocoder");
    case SynthesisEngineType::Pitchcore: return TR("inspector.engine_pitchcore");
    case SynthesisEngineType::Psola:
    default:                             return TR("inspector.engine_psola");
    }
}

juce::String noteEngineName(NoteEngine engine)
{
    switch (engine)
    {
    case NoteEngine::Vocoder:    return TR("inspector.engine_vocoder");
    case NoteEngine::Psola:      return TR("inspector.engine_psola");
    case NoteEngine::Pitchcore:  return TR("inspector.engine_pitchcore");
    case NoteEngine::Inherit:
    default:                     return TR("inspector.engine_inherit");
    }
}
} // namespace

void EnginePanel::ChoiceList::setOptions(std::vector<juce::String> newLabels)
{
    labels = std::move(newLabels);
    rowEnabled.assign(labels.size(), true);
    rowColours.assign(labels.size(), std::nullopt);
    if (selected >= static_cast<int>(labels.size()))
        selected = -1;
    repaint();
}

void EnginePanel::ChoiceList::setRowColour(int index,
                                           std::optional<juce::Colour> colour)
{
    if (index < 0 || index >= static_cast<int>(rowColours.size()))
        return;
    rowColours[static_cast<size_t>(index)] = colour;
    repaint();
}

std::optional<juce::Colour> EnginePanel::ChoiceList::getRowColour(int index) const
{
    if (index < 0 || index >= static_cast<int>(rowColours.size()))
        return std::nullopt;
    return rowColours[static_cast<size_t>(index)];
}

void EnginePanel::ChoiceList::selectRow(int index, bool notify)
{
    if (selected == index)
        return;
    selected = index;
    repaint();
    if (notify && onChange && index >= 0)
        onChange(index);
}

void EnginePanel::ChoiceList::setRowEnabled(int index, bool enabled)
{
    if (index >= 0 && index < static_cast<int>(rowEnabled.size()) &&
        rowEnabled[static_cast<size_t>(index)] != enabled)
    {
        rowEnabled[static_cast<size_t>(index)] = enabled;
        repaint();
    }
}

int EnginePanel::ChoiceList::getPreferredHeight() const
{
    return static_cast<int>(labels.size()) * kRowHeight;
}

int EnginePanel::ChoiceList::rowAt(juce::Point<int> p) const
{
    if (labels.empty() || p.y < 0 || p.y >= static_cast<int>(labels.size()) * kRowHeight)
        return -1;
    return p.y / kRowHeight;
}

void EnginePanel::ChoiceList::mouseDown(const juce::MouseEvent& e)
{
    if (!interactionEnabled)
        return;
    const int row = rowAt(e.getPosition());
    if (row < 0 ||
        (row < static_cast<int>(rowEnabled.size()) && !rowEnabled[static_cast<size_t>(row)]))
        return;
    selectRow(row, true);
}

void EnginePanel::ChoiceList::mouseMove(const juce::MouseEvent& e)
{
    const int row = rowAt(e.getPosition());
    if (row != hovered)
    {
        hovered = row;
        repaint();
    }
}

void EnginePanel::ChoiceList::mouseExit(const juce::MouseEvent&) 
{
    hovered = -1;
    repaint();
}

void EnginePanel::ChoiceList::paint(juce::Graphics& g)
{
    for (size_t i = 0; i < labels.size(); ++i)
    {
        const auto row = juce::Rectangle<int>(0, static_cast<int>(i) * kRowHeight,
                                              getWidth(), kRowHeight).reduced(2, 1);
        const bool isSelected = static_cast<int>(i) == selected;
        const bool enabled = i < rowEnabled.size() && rowEnabled[i];
        const bool isHovered = static_cast<int>(i) == hovered;

        if (isSelected || isHovered)
        {
            g.setColour(isSelected ? APP_COLOR_RAIL_ACTIVE.brighter(0.10f)
                                   : APP_COLOR_RAIL_ACTIVE.withAlpha(0.55f));
            g.fillRoundedRectangle(row.toFloat(), 5.0f);
        }

        const auto dot = juce::Rectangle<float>(
            static_cast<float>(row.getX() + 7), row.toFloat().getCentreY() - 5.0f, 10.0f,
            10.0f);
        const bool hasColour =
            i < rowColours.size() && rowColours[i].has_value();
        if (hasColour)
        {
            // D-309: engine colour dot. The radio centre stays neutral so the
            // colour never reads as "selected" on its own.
            g.setColour(*rowColours[i]);
            g.fillEllipse(dot);
            g.setColour(APP_COLOR_BORDER_HIGHLIGHT);
            g.drawEllipse(dot, 0.8f);
        }
        else
        {
            g.setColour(APP_COLOR_BORDER_HIGHLIGHT);
            g.drawEllipse(dot, 1.2f);
        }
        if (isSelected)
        {
          // 0.6.8: invert the inner selection dot relative to the theme:
          // white in light mode, black in dark mode.
          g.setColour(hasColour ? (currentThemeMode() == 1
                                       ? juce::Colours::white
                                       : juce::Colours::black)
                                : APP_COLOR_PRIMARY);
          g.fillEllipse(dot.reduced(2.2f));
        }

        g.setColour((enabled ? APP_COLOR_TEXT_PRIMARY : APP_COLOR_TEXT_MUTED)
                        .withMultipliedAlpha(enabled ? 1.0f : 0.55f));
        g.setFont(AppFont::getFont(15.5f));
        g.drawText(labels[i], row.withTrimmedLeft(26), juce::Justification::centredLeft,
                   true);
    }
}

void EnginePanel::InfoButton::paintButton(juce::Graphics &g, bool over, bool down)
{
    const auto bounds = getLocalBounds().toFloat().reduced(1.5f);
    const auto ink = over || down ? APP_COLOR_TEXT_PRIMARY
                                  : APP_COLOR_TEXT_MUTED;
    if (over || down)
    {
        g.setColour(APP_COLOR_BUTTON_ACTIVE);
        g.fillEllipse(bounds);
    }
    g.setColour(ink);
    g.drawEllipse(bounds.reduced(0.7f), 1.3f);
    g.setFont(AppFont::getBoldFont(11.5f));
    g.drawText("!", bounds, juce::Justification::centred, false);
}

EnginePanel::EnginePanel(EditorUiMode mode) : editorMode(mode)
{
    auto setupLabel = [this](juce::Label& label, float size, bool bold,
                             juce::Colour colour)
    {
        label.setFont(bold ? AppFont::getBoldFont(size) : AppFont::getFont(size));
        label.setColour(juce::Label::textColourId, colour);
        // Tarea 1: el cajon se lee a la izquierda; nada de rotulos centrados.
        label.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(label);
    };
    setupLabel(engineTitle, 18.0f, true, APP_COLOR_TEXT_MUTED);
    setupLabel(blockTitle, 18.0f, true, APP_COLOR_TEXT_MUTED);
    setupLabel(blockStatus, 12.5f, false, APP_COLOR_TEXT_MUTED);
    engineInfoButton.setTooltip(TR("engine.global_hint"));
    blockInfoButton.setTooltip(TR("engine.block_hint"));
    addAndMakeVisible(engineInfoButton);
    addAndMakeVisible(blockInfoButton);
    setupLabel(deviceTitle, 13.0f, true, APP_COLOR_TEXT_MUTED);
    deviceTitle.setVisible(false);
    setupLabel(blockNotice, 12.5f, false, APP_COLOR_TEXT_PRIMARY);
    blockNotice.setVisible(false);
    blockNotice.setJustificationType(juce::Justification::topLeft);

    addAndMakeVisible(engineChoices);
    addAndMakeVisible(blockChoices);

    engineChoices.onChange = [this](int index) {
        const SynthesisEngineType types[] = {SynthesisEngineType::Vocoder,
                                             SynthesisEngineType::Psola,
                                             SynthesisEngineType::Pitchcore};
        if (index >= 0 && index < 3 && onSynthesisEngineChanged)
            onSynthesisEngineChanged(types[index]);
    };
    blockChoices.onChange = [this](int index) {
        const NoteEngine engines[] = {NoteEngine::Inherit, NoteEngine::Vocoder,
                                      NoteEngine::Psola, NoteEngine::Pitchcore};
        if (index >= 0 && index < 4 && onNoteEngineChanged)
            onNoteEngineChanged(engines[index]);
    };

    deviceButton.setColour(juce::TextButton::buttonColourId,
                           APP_COLOR_SURFACE_RAISED);
    deviceButton.setColour(juce::TextButton::textColourOffId,
                           APP_COLOR_TEXT_PRIMARY);
    deviceButton.onClick = [this] {
        if (deviceNames.isEmpty())
            return;
        juce::PopupMenu menu;
        for (int i = 0; i < deviceNames.size(); ++i)
            menu.addItem(i + 1, deviceNames[i], true, i == deviceIndex);
        auto* panel = this;
        menu.setLookAndFeel(&DarkLookAndFeel::getInstance());
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&deviceButton),
                           [panel](int result) {
                               if (result > 0 && panel->onDeviceChanged)
                                   panel->onDeviceChanged(result - 1);
                           });
    };
    addChildComponent(deviceButton);

    setEditorMode(mode);
    refreshLocalisedText();
    refreshTheme();
    startTimerHz(4);
}

void EnginePanel::refreshTheme()
{
    for (auto *label : {&engineTitle, &blockTitle,
                        &blockStatus, &deviceTitle, &blockNotice})
        label->setColour(juce::Label::textColourId,
                         label == &blockNotice ? APP_COLOR_TEXT_PRIMARY
                                               : APP_COLOR_TEXT_MUTED);
    engineInfoButton.repaint();
    blockInfoButton.repaint();
    deviceButton.setColour(juce::TextButton::buttonColourId, APP_COLOR_BUTTON);
    deviceButton.setColour(juce::TextButton::buttonOnColourId,
                           APP_COLOR_BUTTON_ACTIVE);
    deviceButton.setColour(juce::TextButton::textColourOffId,
                           APP_COLOR_TEXT_PRIMARY);
    repaint();
}

void EnginePanel::setEditorMode(EditorUiMode mode)
{
    editorMode = mode;
    applyModeVisibility();
    resized();
    repaint();
}

void EnginePanel::applyModeVisibility()
{
    const bool advanced = editorMode == EditorUiMode::Advanced;
    blockTitle.setVisible(advanced);
    blockInfoButton.setVisible(advanced);
    blockChoices.setVisible(advanced);
    blockStatus.setVisible(advanced);
    resized();
    repaint();
}

void EnginePanel::refreshLocalisedText()
{
    engineTitle.setText(TR("engine.global_title"), juce::dontSendNotification);
    engineInfoButton.setTooltip(TR("engine.global_hint"));
    blockTitle.setText(TR("engine.block_title"), juce::dontSendNotification);
    blockInfoButton.setTooltip(TR("engine.block_hint"));
    deviceTitle.setText(TR("engine.device"), juce::dontSendNotification);

    engineChoices.setOptions({TR("inspector.engine_vocoder"),
                              TR("inspector.engine_psola"),
                              TR("inspector.engine_pitchcore")});
    blockChoices.setOptions({TR("inspector.engine_inherit"),
                             TR("inspector.engine_vocoder"),
                             TR("inspector.engine_psola"),
                             TR("inspector.engine_pitchcore")});
    engineChoices.setRowEnabled(0, aiAvailable);
    applyEngineColours();
    resized();
    repaint();
}

void EnginePanel::setSynthesisEngine(SynthesisEngineType engine)
{
    globalEngine = engine;
    const int index = engine == SynthesisEngineType::Vocoder   ? 0
                      : engine == SynthesisEngineType::Pitchcore ? 2
                                                                 : 1;
    engineChoices.selectRow(index, false);
    applyEngineColours();
}

void EnginePanel::applyEngineColours()
{
    // D-309: the project rows and the per-block rows use the same palette.
    // "Seguir global" shows the global engine's colour; its radio dot is the
    // neutral one painted by ChoiceList.
    engineChoices.setRowColour(0, engineColours::forEngine(SynthesisEngineType::Vocoder));
    engineChoices.setRowColour(1, engineColours::forEngine(SynthesisEngineType::Psola));
    engineChoices.setRowColour(2, engineColours::forEngine(SynthesisEngineType::Pitchcore));
    blockChoices.setRowColour(0, engineColours::forEngine(globalEngine));
    blockChoices.setRowColour(1, engineColours::forEngine(SynthesisEngineType::Vocoder));
    blockChoices.setRowColour(2, engineColours::forEngine(SynthesisEngineType::Psola));
    blockChoices.setRowColour(3, engineColours::forEngine(SynthesisEngineType::Pitchcore));
}

void EnginePanel::setNoteEngine(std::optional<NoteEngine> engine)
{
    if (!engine)
    {
        blockAvailable = false;
        blockChoices.selectRow(-1, false);
        blockChoices.setInteractionEnabled(false);
        blockChoices.setEnabled(false);
        return;
    }
    blockAvailable = true;
    blockChoices.setEnabled(true);
    blockChoices.setInteractionEnabled(engineEditingEnabled);
    const int index = *engine == NoteEngine::Vocoder    ? 1
                      : *engine == NoteEngine::Psola     ? 2
                      : *engine == NoteEngine::Pitchcore ? 3
                                                         : 0;
    blockChoices.selectRow(index, false);
}

void EnginePanel::setEngineEffective(SynthesisEngineType engine,
                                     std::optional<NoteEngine> refused)
{
    juce::String text = TR("inspector.engine_effective")
                            .replace("{engine}", engineName(engine));
    if (refused)
        text += "\n" + TR("inspector.engine_refused")
                            .replace("{requested}", noteEngineName(*refused));
    blockStatus.setText(text, juce::dontSendNotification);
}

void EnginePanel::setAiResynthesisAvailable(bool available)
{
    aiAvailable = available;
    engineChoices.setRowEnabled(0, available);
}

void EnginePanel::setDeviceOptions(const juce::StringArray& names, int selectedIndex)
{
    deviceNames = names;
    deviceIndex = juce::jlimit(0, juce::jmax(0, names.size() - 1), selectedIndex);
    // 2026-11-28: el selector de dispositivo de inferencia vive en Ajustes.
    // El panel Motor ya no muestra la fila; se conserva la API para el resto.
    juce::ignoreUnused(names, selectedIndex);
    hasDeviceRow = false;
    deviceButton.setVisible(false);
    deviceTitle.setVisible(false);
    deviceRow = {};
    resized();
    repaint();
}

void EnginePanel::setRenderStatusText(const juce::String& text)
{
    renderStatus = text;
    repaint();
}

void EnginePanel::setBlockNotice(const juce::String& text,
                                 const juce::String& tooltip)
{
    pendingBlockNotice = text;
    // V6: the long form (paths, per-file OK/MISSING) never opens a window; it
    // rides the label's tooltip. Setting the notice always replaces it, so an
    // engine message cannot leave the GAME detail behind.
    blockNotice.setTooltip(tooltip);
    applyNotice();
}

void EnginePanel::setEngineEditingEnabled(bool enabled)
{
    if (engineEditingEnabled == enabled)
        return;
    engineEditingEnabled = enabled;
    engineChoices.setInteractionEnabled(enabled);
    // D-309: without an explicit selection the block picker stays disabled
    // even when playback stops.
    blockChoices.setInteractionEnabled(enabled && blockAvailable);
    // D-288: el rail dice por que no se puede, sin dialogo modal (D-263).
    applyNotice();
}

void EnginePanel::applyNotice()
{
    const juce::String message =
        engineEditingEnabled
            ? pendingBlockNotice
            : TR("engine.playback_locked");
    blockNotice.setText(message, juce::dontSendNotification);
    blockNotice.setVisible(message.isNotEmpty());
    resized();
    repaint();
}

void EnginePanel::timerCallback()
{
    if (getNoteEngine)
        setNoteEngine(getNoteEngine());
}

juce::Array<juce::Rectangle<int>> EnginePanel::getAlignedControlBounds() const
{
    return {engineTitle.getBounds(), engineChoices.getBounds(),
            deviceTitle.getBounds(), deviceButton.getBounds(), blockTitle.getBounds(),
            blockChoices.getBounds(), blockStatus.getBounds(),
            blockNotice.getBounds()};
}

bool EnginePanel::areHeadersLeftAligned() const
{
    const auto left = [](const juce::Label& label)
    {
        return label.getJustificationType().testFlags(juce::Justification::left);
    };
    return left(engineTitle) && left(blockTitle) && left(blockStatus) &&
           left(deviceTitle) && left(blockNotice);
}

void EnginePanel::paint(juce::Graphics& g)
{
    g.fillAll(APP_COLOR_DRAWER);

    auto card = [&](juce::Rectangle<int> bounds) {
        g.setColour(APP_COLOR_SURFACE);
        g.fillRoundedRectangle(bounds.toFloat(), 7.0f);
        g.setColour(APP_COLOR_BORDER_SUBTLE);
        g.drawRoundedRectangle(bounds.toFloat().reduced(0.5f), 7.0f, 1.0f);
    };
    card(engineCard);
    if (editorMode == EditorUiMode::Advanced)
        card(blockCard);

    if (hasDeviceRow)
    {
        g.setColour(APP_COLOR_SURFACE);
        g.fillRoundedRectangle(deviceRow.toFloat(), 6.0f);
    }

    if (!noticeCard.isEmpty())
    {
        g.setColour(APP_COLOR_SURFACE_RAISED.withAlpha(0.75f));
        g.fillRoundedRectangle(noticeCard.toFloat(), 6.0f);
        g.setColour(APP_COLOR_BORDER_HIGHLIGHT);
        g.drawRoundedRectangle(noticeCard.toFloat().reduced(0.5f), 6.0f, 1.0f);
    }

    if (renderStatus.isNotEmpty())
    {
        g.setColour(APP_COLOR_TEXT_MUTED);
        g.setFont(AppFont::getFont(12.5f));
        g.drawText(renderStatus,
                   getLocalBounds().withTrimmedLeft(kPad).withTrimmedRight(kPad)
                       .removeFromBottom(30),
                   juce::Justification::topLeft, true);
    }
}

void EnginePanel::resized()
{
    auto area = getLocalBounds().reduced(kPad, 8);
    const auto placeInfo = [](juce::Label& title, juce::Button& info,
                              juce::Rectangle<int> row)
    {
        title.setBounds(row);
        // 0.6.7: larger titles and the help icon anchored at the right edge.
        const int infoWidth = 18;
        info.setBounds(row.getRight() - infoWidth,
                       row.getCentreY() - infoWidth / 2,
                       infoWidth, infoWidth);
    };

    // Project engine first, compactly: the drawer must read top-down as
    // "what renders" before any secondary option.
    placeInfo(engineTitle, engineInfoButton, area.removeFromTop(kTitleHeight));
    area.removeFromTop(8);
    const int engineRows = 3;
    engineCard = area.removeFromTop(kCardPad * 2 + engineRows * kRowHeight);
    // Tarea 1: mismo margen izquierdo y mismo ancho que los rotulos; el inset
    // de la tarjeta es solo vertical para no desplazar los controles.
    engineChoices.setBounds(engineCard.reduced(0, kCardPad));

    // Inference device directly under the project engine, not stranded at
    // the bottom of the drawer.
    if (hasDeviceRow)
    {
        area.removeFromTop(12);
        deviceTitle.setBounds(area.removeFromTop(kTitleHeight));
        deviceRow = area.removeFromTop(32);
        deviceButton.setBounds(deviceRow);
    }
    else
    {
        deviceTitle.setBounds({});
        deviceRow = {};
        deviceButton.setBounds({});
    }

    if (editorMode == EditorUiMode::Advanced)
    {
        area.removeFromTop(16);
        placeInfo(blockTitle, blockInfoButton, area.removeFromTop(kTitleHeight));
        area.removeFromTop(8);
        blockCard = area.removeFromTop(kCardPad * 2 + 4 * kRowHeight);
        blockChoices.setBounds(blockCard.reduced(0, kCardPad));
        area.removeFromTop(6);
        blockStatus.setBounds(area.removeFromTop(40));
    }
    else
    {
        engineInfoButton.setVisible(true);
        blockTitle.setBounds({});
        blockInfoButton.setBounds({});
    }

    // D-267 (aviso de motor): panel de texto, nunca un dialogo modal.
    if (blockNotice.isVisible() && area.getHeight() > 16)
    {
        area.removeFromTop(8);
        noticeCard = area.removeFromTop(juce::jmin(96, area.getHeight()));
        blockNotice.setBounds(noticeCard.reduced(0, 5));
    }
    else
    {
        noticeCard = {};
        blockNotice.setBounds({});
    }
}
