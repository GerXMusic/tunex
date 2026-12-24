// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#include "SettingsShortcuts.h"
#include "../Utils/Core/Localization.h"
#include "../Utils/UI/Theme.h"
#include "Components/AppFont.h"
#include <algorithm>

namespace
{
juce::String trOr(const char* key, const char* fallback)
{
    const auto value = TR(key);
    return value.isEmpty() || value == key ? juce::String(fallback) : value;
}

// 0.6.6: the action is a left-aligned row label; the shortcut is a separate
// editable field on the right that captures the next key combination.
class ShortcutActionButton final : public juce::Button
{
public:
    ShortcutActionButton() : juce::Button(juce::String())
    {
        setWantsKeyboardFocus(false);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        const auto bounds = getLocalBounds().toFloat();
        const bool selected = static_cast<bool>(getProperties()["selected"]);
        const bool enabled = isEnabled();
        if (selected || over || down)
        {
            g.setColour((selected ? APP_COLOR_BUTTON_ACTIVE
                                  : APP_COLOR_BUTTON)
                            .withMultipliedAlpha(enabled ? 1.0f : 0.45f));
            g.fillRoundedRectangle(bounds, APP_BUTTON_CORNER_RADIUS);
        }
        g.setColour((enabled ? APP_COLOR_TEXT_PRIMARY
                             : APP_COLOR_TEXT_MUTED.withAlpha(0.55f)));
        g.setFont(selected ? AppFont::getBoldFont(14.0f)
                           : AppFont::getFont(14.0f));
        g.drawText(getButtonText(), getLocalBounds().withTrimmedLeft(12),
                   juce::Justification::centredLeft, true);
    }
};

class ShortcutFieldButton final : public juce::Button
{
public:
    ShortcutFieldButton() : juce::Button(juce::String())
    {
        setWantsKeyboardFocus(false);
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
        const bool selected = static_cast<bool>(getProperties()["selected"]);
        const bool enabled = isEnabled();
        const auto fill =
            down ? APP_COLOR_BUTTON_ACTIVE
                 : (selected ? APP_COLOR_SURFACE_RAISED
                             : (over ? APP_COLOR_SURFACE_RAISED
                                     : APP_COLOR_SURFACE));
        g.setColour(fill.withMultipliedAlpha(enabled ? 1.0f : 0.5f));
        g.fillRoundedRectangle(bounds, APP_BUTTON_CORNER_RADIUS);
        g.setColour((selected ? APP_COLOR_PRIMARY : APP_COLOR_BORDER)
                        .withMultipliedAlpha(enabled ? (selected ? 0.95f : 0.9f)
                                                     : 0.45f));
        g.drawRoundedRectangle(bounds, APP_BUTTON_CORNER_RADIUS,
                               selected ? 1.5f : 1.0f);
        g.setColour((enabled ? APP_COLOR_TEXT_PRIMARY
                             : APP_COLOR_TEXT_MUTED.withAlpha(0.55f)));
        g.setFont(AppFont::getFont(13.5f));
        g.drawText(getButtonText(), getLocalBounds().reduced(9, 0),
                   juce::Justification::centred, true);
    }
};
} // namespace

const std::vector<ShortcutCatalogEntry>& shortcutCatalog()
{
    static const std::vector<ShortcutCatalogEntry> entries = {
        {CommandIDs::openFile, "command.open_audio", "Abrir", true},
        {CommandIDs::saveProject, "command.save_project", "Guardar", true},
        {CommandIDs::saveProjectAs, "command.save_project_as", "Guardar como", true},
        {CommandIDs::exportAudio, "command.export_audio", "Exportar audio", true},
        {CommandIDs::exportMidi, "command.export_midi", "Exportar MIDI", true},
        {CommandIDs::quit, "command.quit", "Salir", true},
        {CommandIDs::undo, "command.undo", "Deshacer", true},
        {CommandIDs::redo, "command.redo", "Rehacer", true},
        {CommandIDs::selectAll, "command.select_all", "Seleccionar todo", true},
        {CommandIDs::showSettings, "command.settings", "Ajustes", true},
        {CommandIDs::showAbout, "command.about", "Acerca de", true},
        {CommandIDs::showDeltaPitch, "command.show_delta_pitch", "Mostrar delta", true},
        {CommandIDs::showBasePitch, "command.show_base_pitch", "Mostrar base", true},
        {CommandIDs::zoomFull, "command.zoom_full", "Encuadrar todo", true},
        {CommandIDs::playPause, "command.play_pause", "Reproducir/Pausar", true},
        {CommandIDs::stop, "command.stop", "Parar", true},
        {CommandIDs::goToStart, "command.go_to_start", "Ir al inicio", true},
        {CommandIDs::goToEnd, "command.go_to_end", "Ir al final", true},
        {CommandIDs::activateMainTool, "command.main_tool", "Herramienta Ratón", true},
        {CommandIDs::activatePitchTool, "command.pitch_tool", "Herramienta Afinación", true},
        {CommandIDs::activateFormantTool, "command.formant_tool", "Herramienta Formante", true},
        {CommandIDs::activateAmplitudeTool, "command.amplitude_tool", "Herramienta Amplitud", true},
        {CommandIDs::activateTimingTool, "command.timing_tool", "Herramienta Tiempo", true},
        {CommandIDs::activateSeparationTool, "command.split_tool", "Herramienta Separación", true},
        {CommandIDs::correctPitch, "command.correct_pitch", "Corregir afinación", true},
        {CommandIDs::quantizeTime, "command.quantize_time", "Cuantizar tiempo", true},
        {CommandIDs::leveling, "command.leveling", "Nivelar", true},
        {CommandIDs::deleteNotes, "command.delete_notes", "Eliminar nota(s)", true},
        {CommandIDs::muteNotes, "command.mute_notes", "Silenciar", true},
        {CommandIDs::unmuteNotes, "command.unmute_notes", "Reactivar", true},
        {CommandIDs::mergeNotes, "command.merge_notes", "Unir con vecina", true},
        {CommandIDs::resetPitch, "command.reset_pitch", "Restablecer tono", true},
        {CommandIDs::resetFormant, "command.reset_formant", "Restablecer formante", true},
        {CommandIDs::resetAmplitude, "command.reset_amplitude", "Restablecer amplitud", true},
        {CommandIDs::resetTiming, "command.reset_timing", "Restablecer tiempo", true},
        {CommandIDs::resetAllEdits, "command.reset_all", "Restablecer todas las ediciones", true},
        {CommandIDs::cutNotes, "command.cut_notes", "Cortar (no disponible)", false},
        {CommandIDs::copyNotes, "command.copy_notes", "Copiar (no disponible)", false},
        {CommandIDs::pasteNotes, "command.paste_notes", "Pegar (no disponible)", false},
        {0, "shortcut.separate_s", "Separar S (sin comando)", false},
        {0, "shortcut.select_next", "Navegar notas con flechas (gesto)", false},
        {0, "shortcut.layers_actions", "Capas: ojo, pin, renombrar, aplicar (sin comando)", false},
        {0, "shortcut.harmony_actions", "Macros de armonía: subir/bajar (sin comando)", false},
    };
    return entries;
}

namespace ShortcutStore
{
void applySavedMappings(juce::ApplicationCommandManager& manager,
                        const juce::String& json)
{
    auto* mappings = manager.getKeyMappings();
    if (mappings == nullptr)
        return;
    mappings->resetToDefaultMappings();
    if (json.isEmpty())
        return;

    juce::var parsed;
    if (juce::JSON::parse(json, parsed).failed())
        return;
    if (const auto* array = parsed.getArray())
    {
        for (const auto& item : *array)
        {
            if (!item.isObject())
                continue;
            const auto* obj = item.getDynamicObject();
            if (obj == nullptr)
                continue;
            const int commandId = static_cast<int>(obj->getProperty("command"));
            if (commandId == 0)
                continue;
            mappings->clearAllKeyPresses(static_cast<juce::CommandID>(commandId));
            if (const auto* keys = obj->getProperty("keys").getArray())
            {
                for (const auto& keyVar : *keys)
                {
                    const auto key = juce::KeyPress::createFromDescription(keyVar.toString());
                    if (key.getKeyCode() != 0)
                    {
                        mappings->removeKeyPress(key);
                        mappings->addKeyPress(static_cast<juce::CommandID>(commandId), key);
                    }
                }
            }
        }
    }
}

juce::String captureMappings(juce::ApplicationCommandManager& manager)
{
    auto* mappings = manager.getKeyMappings();
    if (mappings == nullptr)
        return {};
    juce::Array<juce::var> saved;
    for (const auto& entry : shortcutCatalog())
    {
        if (entry.id == 0 || !entry.available)
            continue;
        auto* obj = new juce::DynamicObject();
        obj->setProperty("command", static_cast<int>(entry.id));
        juce::Array<juce::var> keys;
        for (const auto& key : mappings->getKeyPressesAssignedToCommand(entry.id))
            if (key.getKeyCode() != 0)
                keys.add(key.getTextDescription());
        obj->setProperty("keys", juce::var(keys));
        saved.add(juce::var(obj));
    }
    return juce::JSON::toString(juce::var(saved), true);
}
} // namespace ShortcutStore

juce::String describeShortcutKey(const juce::KeyPress& key)
{
    juce::StringArray parts;
    const auto mods = key.getModifiers();
#if JUCE_MAC
    if (mods.isCommandDown()) parts.add("Cmd");
    if (mods.isCtrlDown()) parts.add("Ctrl");
#else
    // On Windows/Linux JUCE maps commandModifier to Ctrl; checking both
    // produced the impossible "Ctrl + Cmd + O" in the list.
    if (mods.isCtrlDown()) parts.add("Ctrl");
#endif
    if (mods.isAltDown()) parts.add("Alt");
    if (mods.isShiftDown()) parts.add("Shift");

    const int code = key.getKeyCode();
    juce::String name;
    if (code == juce::KeyPress::escapeKey)          name = "Esc";
    else if (code == juce::KeyPress::returnKey)     name = "Enter";
    else if (code == juce::KeyPress::tabKey)        name = "Tab";
    else if (code == juce::KeyPress::spaceKey)      name = "Space";
    else if (code == juce::KeyPress::deleteKey)     name = "Del";
    else if (code == juce::KeyPress::backspaceKey)  name = "Backspace";
    else if (code == juce::KeyPress::upKey)         name = "Up";
    else if (code == juce::KeyPress::downKey)       name = "Down";
    else if (code == juce::KeyPress::leftKey)       name = "Left";
    else if (code == juce::KeyPress::rightKey)      name = "Right";
    else if (code == juce::KeyPress::homeKey)       name = "Home";
    else if (code == juce::KeyPress::endKey)        name = "End";
    else if (code >= juce::KeyPress::F1Key &&
             code <= juce::KeyPress::F12Key)
        name = "F" + juce::String(code - juce::KeyPress::F1Key + 1);
    if (name.isEmpty() && code > 32 && code < 127)
        name = juce::String::charToString(static_cast<juce::juce_wchar>(code))
                   .toUpperCase();
    if (name.isEmpty())
        name = key.getTextDescription().retainCharacters(
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+");
    if (name.isEmpty())
        name = trOr("shortcut.key", "Tecla");
    parts.add(name);
    return parts.joinIntoString(" + ");
}

void SettingsShortcuts::styleTopButtons()
{
    for (auto* button : {&assignButton, &clearButton, &restoreButton})
    {
        button->setColour(juce::TextButton::buttonColourId, APP_COLOR_BUTTON);
        button->setColour(juce::TextButton::buttonOnColourId,
                          APP_COLOR_BUTTON_ACTIVE);
        button->setColour(juce::TextButton::textColourOffId,
                          APP_COLOR_TEXT_PRIMARY);
        button->setColour(juce::TextButton::textColourOnId,
                          APP_COLOR_TEXT_PRIMARY);
    }
}

void SettingsShortcuts::refreshTheme()
{
    styleTopButtons();
    status.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
    refreshCanvasScrollBar(viewport.getVerticalScrollBar());
    refreshLabels();
    content.repaint();
    repaint();
}

SettingsShortcuts::SettingsShortcuts(SettingsManager* manager)
    : settingsManager(manager)
{
    setOpaque(false);
    setWantsKeyboardFocus(true);
    for (auto* button : {&assignButton, &clearButton, &restoreButton})
    {
        button->setWantsKeyboardFocus(false);
        addAndMakeVisible(*button);
    }
    styleTopButtons();
    assignButton.onClick = [this] { beginCaptureForRow(selectedRow); };
    clearButton.onClick = [this] { clearSelected(); };
    restoreButton.onClick = [this] { restoreDefaults(); };

    status.setFont(AppFont::getFont(12.5f));
    status.setColour(juce::Label::textColourId, APP_COLOR_TEXT_MUTED);
    addAndMakeVisible(status);

    viewport.setViewedComponent(&content, false);
    viewport.setScrollBarsShown(true, false);
    addAndMakeVisible(viewport);
    refreshCanvasScrollBar(viewport.getVerticalScrollBar());
    rebuildRows();
    refreshLabels();
    refreshTheme();
}

SettingsShortcuts::~SettingsShortcuts()
{
    viewport.setViewedComponent(nullptr, false);
}

void SettingsShortcuts::setCommandManager(juce::ApplicationCommandManager* manager)
{
    commandManager = manager;
    refreshLabels();
}

void SettingsShortcuts::beginCaptureForRow(int rowIndex)
{
    if (rowIndex < 0 || rowIndex >= static_cast<int>(rows.size()) ||
        !rows[static_cast<size_t>(rowIndex)]->entry.available ||
        rows[static_cast<size_t>(rowIndex)]->entry.id == 0 ||
        commandManager == nullptr)
        return;
    selectedRow = rowIndex;
    captureCommand = rows[static_cast<size_t>(rowIndex)]->entry.id;
    status.setText(trOr("shortcut.press_combo",
                        "Presiona una combinacion (Esc cancela, Supr borra)"),
                   juce::dontSendNotification);
    refreshLabels();
    grabKeyboardFocus();
}

void SettingsShortcuts::rebuildRows()
{
    rows.clear();
    const auto& catalog = shortcutCatalog();
    rows.reserve(catalog.size());
    for (size_t i = 0; i < catalog.size(); ++i)
    {
        auto row = std::make_unique<Row>();
        row->entry = catalog[i];
        auto action = std::make_unique<ShortcutActionButton>();
        action->onClick = [this, i]
        { selectRowForTest(static_cast<int>(i)); };
        content.addAndMakeVisible(*action);

        auto field = std::make_unique<ShortcutFieldButton>();
        field->onClick = [this, i]
        { beginCaptureForRow(static_cast<int>(i)); };
        content.addAndMakeVisible(*field);

        row->actionButton = std::move(action);
        row->shortcutButton = std::move(field);
        rows.push_back(std::move(row));
    }
    if (!rows.empty())
        selectedRow = 0;
    content.setSize(560, juce::jmax(1, static_cast<int>(rows.size())) * rowHeight);
    refreshLabels();
}

juce::String SettingsShortcuts::getShortcutTextForRow(int index) const
{
    if (index < 0 || index >= static_cast<int>(rows.size()))
        return {};
    const auto& row = *rows[static_cast<size_t>(index)];
    if (row.entry.id == 0 || !row.entry.available)
        return "-";
    if (commandManager == nullptr || commandManager->getKeyMappings() == nullptr)
        return row.entry.available ? "..." : "-";
    juce::StringArray parts;
    for (const auto& key :
         commandManager->getKeyMappings()->getKeyPressesAssignedToCommand(row.entry.id))
        if (key.getKeyCode() != 0)
            parts.add(describeShortcutKey(key));
    return parts.isEmpty() ? trOr("shortcut.no_shortcut", "Sin atajo")
                           : parts.joinIntoString(", ");
}

void SettingsShortcuts::refreshLabels()
{
    assignButton.setButtonText(trOr("shortcut.assign", "Asignar..."));
    clearButton.setButtonText(trOr("shortcut.clear", "Quitar"));
    restoreButton.setButtonText(trOr("shortcut.restore", "Restablecer"));
    for (int i = 0; i < static_cast<int>(rows.size()); ++i)
    {
        auto& row = *rows[static_cast<size_t>(i)];
        juce::String label = TR(row.entry.labelKey);
        if (label == row.entry.labelKey || label.isEmpty())
            label = row.entry.fallback;
        const bool available = commandManager != nullptr &&
                               row.entry.available && row.entry.id != 0;
        const bool isSelected = i == selectedRow;
        if (row.actionButton != nullptr)
        {
            row.actionButton->setButtonText(label);
            row.actionButton->setEnabled(available);
            row.actionButton->getProperties().set("selected", isSelected);
            row.actionButton->repaint();
        }
        if (row.shortcutButton != nullptr)
        {
            juce::String text = getShortcutTextForRow(i);
            if (isSelected && captureCommand != 0)
                text = "...";
            row.shortcutButton->setButtonText(text);
            row.shortcutButton->setEnabled(available);
            row.shortcutButton->getProperties().set("selected", isSelected);
            row.shortcutButton->repaint();
        }
    }
    const bool valid = selectedRow >= 0 &&
                       selectedRow < static_cast<int>(rows.size()) &&
                       commandManager != nullptr &&
                       rows[static_cast<size_t>(selectedRow)]->entry.available &&
                       rows[static_cast<size_t>(selectedRow)]->entry.id != 0;
    assignButton.setEnabled(valid);
    clearButton.setEnabled(valid);
    restoreButton.setEnabled(commandManager != nullptr);
}

void SettingsShortcuts::refreshStatusForSelection()
{
    refreshLabels();
    if (!isCapturing())
        status.setText({}, juce::dontSendNotification);
}

void SettingsShortcuts::selectRowForTest(int index)
{
    if (index < 0 || index >= static_cast<int>(rows.size()))
        return;
    selectedRow = index;
    captureCommand = 0;
    refreshLabels();
    status.setText({}, juce::dontSendNotification);
}

void SettingsShortcuts::persist()
{
    if (settingsManager == nullptr || commandManager == nullptr)
        return;
    settingsManager->setShortcutMapJson(
        ShortcutStore::captureMappings(*commandManager));
    settingsManager->saveConfig();
    commandManager->commandStatusChanged();
}

void SettingsShortcuts::applyKeyToSelected(const juce::KeyPress& key)
{
    if (selectedRow < 0 || selectedRow >= static_cast<int>(rows.size()) ||
        commandManager == nullptr || commandManager->getKeyMappings() == nullptr)
        return;
    const auto id = rows[static_cast<size_t>(selectedRow)]->entry.id;
    if (id == 0 || !rows[static_cast<size_t>(selectedRow)]->entry.available)
        return;
    auto* mappings = commandManager->getKeyMappings();
    // A key has one owner: moving it removes it from any command that had it.
    mappings->removeKeyPress(key);
    mappings->clearAllKeyPresses(id);
    mappings->addKeyPress(id, key);
    captureCommand = 0;
    status.setText(trOr("shortcut.assigned", "Atajo asignado: {key}")
                       .replace("{key}", describeShortcutKey(key)),
                   juce::dontSendNotification);
    persist();
    refreshLabels();
}

void SettingsShortcuts::clearSelected()
{
    if (commandManager == nullptr || commandManager->getKeyMappings() == nullptr ||
        selectedRow < 0 || selectedRow >= static_cast<int>(rows.size()))
        return;
    const auto id = rows[static_cast<size_t>(selectedRow)]->entry.id;
    if (id == 0 || !rows[static_cast<size_t>(selectedRow)]->entry.available)
        return;
    commandManager->getKeyMappings()->clearAllKeyPresses(id);
    captureCommand = 0;
    status.setText(trOr("shortcut.cleared", "Atajo quitado"),
                   juce::dontSendNotification);
    persist();
    refreshLabels();
}

void SettingsShortcuts::restoreDefaults()
{
    if (commandManager == nullptr || commandManager->getKeyMappings() == nullptr)
        return;
    commandManager->getKeyMappings()->resetToDefaultMappings();
    captureCommand = 0;
    status.setText(trOr("shortcut.restored", "Atajos restablecidos"),
                   juce::dontSendNotification);
    persist();
    refreshLabels();
}

bool SettingsShortcuts::keyPressed(const juce::KeyPress& key)
{
    if (captureCommand == 0)
        return false;
    if (key == juce::KeyPress::escapeKey)
    {
        captureCommand = 0;
        status.setText(trOr("shortcut.cancelled", "Captura cancelada"),
                       juce::dontSendNotification);
        return true;
    }
    if ((key.getKeyCode() == juce::KeyPress::deleteKey ||
         key.getKeyCode() == juce::KeyPress::backspaceKey) &&
        key.getModifiers().isAnyModifierKeyDown() == false)
    {
        clearSelected();
        return true;
    }
    if (key.getKeyCode() == 0 || key.getTextDescription().isEmpty())
        return true;
    applyKeyToSelected(key);
    return true;
}

bool SettingsShortcuts::assignKeyForTest(const juce::KeyPress& key)
{
    if (!isCapturing())
        return false;
    return keyPressed(key);
}

bool SettingsShortcuts::clearSelectedForTest()
{
    if (selectedRow < 0 || selectedRow >= static_cast<int>(rows.size()) ||
        commandManager == nullptr)
        return false;
    clearSelected();
    return true;
}

bool SettingsShortcuts::restoreDefaultsForTest()
{
    if (commandManager == nullptr)
        return false;
    restoreDefaults();
    return true;
}

void SettingsShortcuts::paint(juce::Graphics& g)
{
    g.fillAll(APP_COLOR_SURFACE_ALT.withAlpha(0.35f));
}

void SettingsShortcuts::resized()
{
    auto area = getLocalBounds().reduced(4);
    auto top = area.removeFromTop(30);
    assignButton.setBounds(top.removeFromLeft(110));
    top.removeFromLeft(6);
    clearButton.setBounds(top.removeFromLeft(90));
    top.removeFromLeft(6);
    restoreButton.setBounds(top.removeFromLeft(120));
    area.removeFromTop(4);
    status.setBounds(area.removeFromTop(20));
    area.removeFromTop(4);
    viewport.setBounds(area);
    const int width = juce::jmax(120, viewport.getWidth() -
                                          viewport.getScrollBarThickness() - 2);
    content.setSize(width, juce::jmax(1, static_cast<int>(rows.size())) * rowHeight);
    const int fieldWidth = juce::jlimit(96, 165, width / 3);
    constexpr int columnGap = 8;
    const int actionWidth = juce::jmax(40, width - fieldWidth - columnGap);
    for (int i = 0; i < static_cast<int>(rows.size()); ++i)
    {
        auto& row = *rows[static_cast<size_t>(i)];
        const int y = i * rowHeight;
        if (row.actionButton != nullptr)
            row.actionButton->setBounds(0, y + 1, actionWidth, rowHeight - 2);
        if (row.shortcutButton != nullptr)
            row.shortcutButton->setBounds(actionWidth + columnGap, y + 2,
                                          fieldWidth, rowHeight - 5);
    }
}
