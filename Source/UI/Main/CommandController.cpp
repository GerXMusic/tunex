// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// Application commands, key bindings and dispatch, extracted from
// MainComponent.cpp without changing any command or shortcut.

#include "CommandController.h"

#include "../MainComponent.h"
#include "../Commands.h"
#include "../../Utils/Core/Localization.h"

EditorTool CommandController::toolGroupOfActive() const
{
  return groupToolOf(owner.pianoRoll.getCurrentEditorTool());
}

void CommandController::getAllCommands(juce::Array<juce::CommandID> &commands)
{
  // Register all application commands that MainComponent handles
  const juce::CommandID commandArray[] = {
      // File commands
      CommandIDs::openFile,
      CommandIDs::saveProject,
      CommandIDs::saveProjectAs,
      CommandIDs::exportAudio,
      CommandIDs::exportMidi,
      CommandIDs::quit,

      // Edit commands
      CommandIDs::undo,
      CommandIDs::redo,
      CommandIDs::selectAll,

      // View commands
      CommandIDs::showSettings,
      CommandIDs::showAbout,
      CommandIDs::showDeltaPitch,
      CommandIDs::showBasePitch,
      CommandIDs::zoomFull,

      // Transport commands
      CommandIDs::playPause,
      CommandIDs::stop,
      CommandIDs::goToStart,
      CommandIDs::goToEnd,

      // Editing tools, Melodyne order and shortcuts (F1..F6).
      CommandIDs::activateMainTool,
      CommandIDs::activatePitchTool,
      CommandIDs::activateFormantTool,
      CommandIDs::activateAmplitudeTool,
      CommandIDs::activateTimingTool,
      CommandIDs::activateSeparationTool,

      // Melodyne macros and note commands.
      CommandIDs::correctPitch,
      CommandIDs::quantizeTime,
      CommandIDs::leveling,
      CommandIDs::cutNotes,
      CommandIDs::copyNotes,
      CommandIDs::pasteNotes,
      CommandIDs::deleteNotes,
      CommandIDs::muteNotes,
      CommandIDs::unmuteNotes,
      CommandIDs::mergeNotes,
      CommandIDs::resetPitch,
      CommandIDs::resetFormant,
      CommandIDs::resetAmplitude,
      CommandIDs::resetTiming,
      CommandIDs::resetAllEdits};

  commands.addArray(commandArray, sizeof(commandArray) / sizeof(commandArray[0]));
}

void CommandController::getCommandInfo(juce::CommandID commandID,
                                       juce::ApplicationCommandInfo &result)
{
  const auto primaryModifier =
#if JUCE_MAC
      juce::ModifierKeys::commandModifier;
#else
      juce::ModifierKeys::ctrlModifier;
#endif
  auto *project = owner.getProject();
  switch (commandID)
  {
  // File commands
  case CommandIDs::openFile:
    result.setInfo(TR("command.open_audio"), TR("command.open_audio.desp"), TR("menu.file"), 0);
    result.addDefaultKeypress('o', primaryModifier);
    break;

  case CommandIDs::saveProject:
    result.setInfo(TR("command.save_project"), TR("command.save_project.desp"), TR("menu.file"), 0);
    result.addDefaultKeypress('s', primaryModifier);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::saveProjectAs:
    result.setInfo(TR("command.save_project_as"), TR("command.save_project_as.desp"),
                   TR("menu.file"), 0);
    result.addDefaultKeypress('s', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::exportAudio:
    result.setInfo(TR("command.export_audio"), TR("command.export_audio.desp"), TR("menu.file"), 0);
    result.addDefaultKeypress('e', primaryModifier);
    result.setActive(project != nullptr &&
                     project->getAudioData().waveform.getNumSamples() > 0);
    break;

  case CommandIDs::exportMidi:
    result.setInfo(TR("command.export_midi"), TR("command.export_midi.desp"), TR("menu.file"), 0);
    result.setActive(project != nullptr && !project->getNotes().empty());
    break;

  case CommandIDs::quit:
    result.setInfo(TR("command.quit"), TR("command.quit.desp"), TR("menu.file"), 0);
    result.addDefaultKeypress('q', primaryModifier);
    result.setActive(!owner.isPluginMode());
    break;

  // Edit commands
  case CommandIDs::undo:
    result.setInfo(TR("command.undo"), TR("command.undo.desp"), TR("menu.edit"), 0);
    result.addDefaultKeypress('z', primaryModifier);
    result.setActive(owner.isPluginMode() ||
                     (owner.undoManager != nullptr && owner.undoManager->canUndo()));
    break;

  case CommandIDs::redo:
    result.setInfo(TR("command.redo"), TR("command.redo.desp"), TR("menu.edit"), 0);
#if JUCE_MAC
    result.addDefaultKeypress('z', primaryModifier | juce::ModifierKeys::shiftModifier);
#else
    // Melodyne's "Redo (alternative)" and the Windows convention.
    result.addDefaultKeypress('y', primaryModifier);
    result.addDefaultKeypress('z', primaryModifier | juce::ModifierKeys::shiftModifier);
#endif
    result.setActive(owner.isPluginMode() ||
                     (owner.undoManager != nullptr && owner.undoManager->canRedo()));
    break;

  case CommandIDs::selectAll:
    result.setInfo(TR("command.select_all"), TR("command.select_all.desp"), TR("menu.edit"), 0);
    result.addDefaultKeypress('a', primaryModifier);
    result.setActive(project != nullptr);
    break;

  // View commands
  case CommandIDs::showSettings:
    result.setInfo(TR("command.settings"), TR("command.settings.desp"), TR("menu.view"), 0);
    result.addDefaultKeypress(',', primaryModifier);
    break;

  case CommandIDs::showAbout:
    result.setInfo(TR("command.about"), TR("command.about.desp"), TR("menu.view"), 0);
    break;

  case CommandIDs::showDeltaPitch:
    result.setInfo(TR("command.show_delta_pitch"), TR("command.show_delta_pitch.desp"), TR("menu.view"), 0);
    result.addDefaultKeypress('d', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setTicked(owner.settingsManager->getShowDeltaPitch());
    break;

  case CommandIDs::showBasePitch:
    result.setInfo(TR("command.show_base_pitch"), TR("command.show_base_pitch.desp"), TR("menu.view"), 0);
    result.addDefaultKeypress('b', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setTicked(owner.settingsManager->getShowBasePitch());
    break;

  case CommandIDs::zoomFull:
    // Cubase's "Zoom Full" key.
    result.setInfo(TR("command.zoom_full"), TR("command.zoom_full.desp"), TR("menu.view"), 0);
    result.addDefaultKeypress('f', juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr);
    break;

  // Transport commands
  case CommandIDs::playPause:
    result.setInfo(TR("command.play_pause"), TR("command.play_pause.desp"), TR("category.transport"), 0);
    // In plugin mode space is normally left to the host. JUCE's Windows peer
    // forwards unhandled keys to the host window, but the Linux X11 peer does
    // not, so a focused editor would swallow space. Bind it on Linux; the
    // setActive() guard below keeps it inert without ARA transport control.
   #if JUCE_LINUX || JUCE_BSD
    result.addDefaultKeypress(juce::KeyPress::spaceKey, juce::ModifierKeys::noModifiers);
   #else
    if (!owner.isPluginMode())
    {
      result.addDefaultKeypress(juce::KeyPress::spaceKey, juce::ModifierKeys::noModifiers);
      // Melodyne's stand-alone Play is the numeric keypad Enter. JUCE exposes
      // it as returnKey; Space stays as the DAW-style alternative.
      result.addDefaultKeypress(juce::KeyPress::returnKey, juce::ModifierKeys::noModifiers);
    }
   #endif
    // Non-ARA plugin mode has no host transport to drive.
    result.setActive(project != nullptr && owner.hostTransportControlAvailable);
    break;

  case CommandIDs::stop:
    result.setInfo(TR("command.stop"), TR("command.stop.desp"), TR("category.transport"), 0);
    result.addDefaultKeypress(juce::KeyPress::escapeKey, juce::ModifierKeys::noModifiers);
    if (!owner.isPluginMode())
      result.addDefaultKeypress(juce::KeyPress::numberPad0,
                                juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && owner.isPlaying &&
                     owner.hostTransportControlAvailable);
    break;

  case CommandIDs::goToStart:
    result.setInfo(TR("command.go_to_start"), TR("command.go_to_start.desp"), TR("category.transport"), 0);
    result.addDefaultKeypress(juce::KeyPress::homeKey, juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::goToEnd:
    result.setInfo(TR("command.go_to_end"), TR("command.go_to_end.desp"), TR("category.transport"), 0);
    result.addDefaultKeypress(juce::KeyPress::endKey, juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr);
    break;

  // Editing tools, Melodyne order. F1..F6 map to the six groups (Mouse,
  // Pitch, Formant, Amplitude, Time, Separation). 0.3.0 (V2): the tick follows
  // the ACTIVE tool's group, so a variant (Mano, Lupa, Modulation, Tilt,
  // Separation with space) keeps its group ticked. Formant and Amplitude stay
  // inactive until V3 connects their gesture; Pencil never activates.
  case CommandIDs::activateMainTool:
    result.setInfo(TR("command.main_tool"), TR("command.main_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress(juce::KeyPress::F1Key,
                              juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && owner.toolGroupEnabled);
    result.setTicked(toolGroupOfActive() == EditorTool::Main);
    break;

  case CommandIDs::activatePitchTool:
    result.setInfo(TR("command.pitch_tool"), TR("command.pitch_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress(juce::KeyPress::F2Key,
                              juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && owner.toolGroupEnabled);
    result.setTicked(toolGroupOfActive() == EditorTool::Pitch);
    break;

  case CommandIDs::activateFormantTool:
    result.setInfo(TR("command.formant_tool"), TR("command.formant_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress(juce::KeyPress::F3Key,
                              juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && owner.toolGroupEnabled);
    result.setTicked(toolGroupOfActive() == EditorTool::Formant);
    break;

  case CommandIDs::activateAmplitudeTool:
    result.setInfo(TR("command.amplitude_tool"),
                   TR("command.amplitude_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress(juce::KeyPress::F4Key,
                              juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && owner.toolGroupEnabled);
    result.setTicked(toolGroupOfActive() == EditorTool::Amplitude);
    break;

  case CommandIDs::activateTimingTool:
    result.setInfo(TR("command.timing_tool"), TR("command.timing_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress(juce::KeyPress::F5Key,
                              juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && owner.toolGroupEnabled);
    result.setTicked(toolGroupOfActive() == EditorTool::Timing);
    break;

  case CommandIDs::activateSeparationTool:
    result.setInfo(TR("command.split_tool"), TR("command.split_tool.desp"),
                   TR("category.edit_mode"), 0);
    result.addDefaultKeypress(juce::KeyPress::F6Key,
                              juce::ModifierKeys::noModifiers);
    result.setActive(project != nullptr && owner.toolGroupEnabled);
    result.setTicked(toolGroupOfActive() == EditorTool::Timing);
    break;

  // Melodyne macros.
  case CommandIDs::correctPitch:
    result.setInfo(TR("command.correct_pitch"), TR("command.correct_pitch.desp"),
                   TR("category.macros"), 0);
    result.addDefaultKeypress('p', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr);
    break;

  case CommandIDs::quantizeTime:
    result.setInfo(TR("command.quantize_time"), TR("command.quantize_time.desp"),
                   TR("category.macros"), 0);
    result.addDefaultKeypress('t', primaryModifier | juce::ModifierKeys::shiftModifier);
    result.setActive(project != nullptr || owner.pianoRoll.hasDocumentSelection());
    break;

  case CommandIDs::leveling:
    result.setInfo(TR("command.leveling"), TR("command.leveling.desp"),
                   TR("category.macros"), 0);
    result.setActive(project != nullptr || owner.pianoRoll.hasDocumentSelection());
    break;

  // Note commands. Cut/Copy/Paste/Delete are Melodyne's, but the audio
  // clipboard and note deletion are not implemented yet, so they stay
  // inactive instead of promising an edit that would do nothing.
  case CommandIDs::cutNotes:
    result.setInfo(TR("command.cut_notes"), TR("command.cut_notes.desp"),
                   TR("menu.edit"), 0);
    result.setActive(false);
    break;

  case CommandIDs::copyNotes:
    result.setInfo(TR("command.copy_notes"), TR("command.copy_notes.desp"),
                   TR("menu.edit"), 0);
    result.setActive(false);
    break;

  case CommandIDs::pasteNotes:
    result.setInfo(TR("command.paste_notes"), TR("command.paste_notes.desp"),
                   TR("menu.edit"), 0);
    result.setActive(false);
    break;

  case CommandIDs::deleteNotes:
    result.setInfo(TR("command.delete_notes"), TR("command.delete_notes.desp"),
                   TR("menu.edit"), 0);
    result.addDefaultKeypress(juce::KeyPress::deleteKey, 0);
    // N3: a selection that reaches other items counts too: the delete is a
    // batch then, and the active item's own list may be empty.
    result.setActive(owner.pianoRoll.hasDocumentSelection() ||
                     (project != nullptr &&
                      !owner.pianoRoll.getSelectedNotes().empty()));
    break;

  case CommandIDs::muteNotes:
    result.setInfo(TR("command.mute_notes"), TR("command.mute_notes.desp"),
                   TR("menu.edit"), 0);
    result.setActive(owner.pianoRoll.hasDocumentSelection() ||
                     (project != nullptr &&
                      !owner.pianoRoll.getSelectedNotes().empty()));
    break;

  case CommandIDs::unmuteNotes:
    result.setInfo(TR("command.unmute_notes"), TR("command.unmute_notes.desp"),
                   TR("menu.edit"), 0);
    result.setActive(owner.pianoRoll.hasDocumentSelection() ||
                     (project != nullptr &&
                      !owner.pianoRoll.getSelectedNotes().empty()));
    break;

  case CommandIDs::mergeNotes:
    result.setInfo(TR("command.merge_notes"), TR("command.merge_notes.desp"),
                   TR("menu.edit"), 0);
    result.setActive(project != nullptr &&
                     owner.pianoRoll.getSelectedNotes().size() == 1 &&
                     owner.pianoRoll.canGlueTarget(true));
    break;

  // Melodyne's Reset Individual Edits submenu.
  case CommandIDs::resetPitch:
  case CommandIDs::resetFormant:
  case CommandIDs::resetAmplitude:
  case CommandIDs::resetTiming:
  case CommandIDs::resetAllEdits:
  {
    const char* key = commandID == CommandIDs::resetPitch      ? "command.reset_pitch"
                      : commandID == CommandIDs::resetFormant   ? "command.reset_formant"
                      : commandID == CommandIDs::resetAmplitude ? "command.reset_amplitude"
                      : commandID == CommandIDs::resetTiming    ? "command.reset_timing"
                                                                : "command.reset_all";
    result.setInfo(TR(key), juce::String(), TR("menu.reset"), 0);
    result.setActive(project != nullptr &&
                     !owner.pianoRoll.getSelectedNotes().empty());
    break;
  }

  default:
    break;
  }
}

bool CommandController::perform(const juce::ApplicationCommandTarget::InvocationInfo &info)
{
  switch (info.commandID)
  {
  // File commands
  case CommandIDs::openFile:
    owner.openFile();
    return true;

  case CommandIDs::saveProject:
    owner.saveProject();
    return true;

  case CommandIDs::saveProjectAs:
    owner.saveProject(true);
    return true;

  case CommandIDs::exportAudio:
    owner.exportFile();
    return true;

  case CommandIDs::exportMidi:
    owner.exportMidiFile();
    return true;

  case CommandIDs::quit:
    juce::JUCEApplication::getInstance()->systemRequestedQuit();
    return true;

  // Edit commands
  case CommandIDs::undo:
    if (owner.isPluginMode())
    {
      if (owner.undoManager != nullptr && owner.undoManager->canUndo())
        owner.undo();
      return true; // Consume in plugin mode to avoid host-level undo conflicts
    }
    owner.undo();
    return true;

  case CommandIDs::redo:
    if (owner.isPluginMode())
    {
      if (owner.undoManager != nullptr && owner.undoManager->canRedo())
        owner.redo();
      return true; // Consume in plugin mode to avoid host-level redo conflicts
    }
    owner.redo();
    return true;

  case CommandIDs::selectAll:
    // N2: in track mode the document selection is the target, so "select all"
    // reaches the notes of every item of the track (both takes, deduplicated).
    if (owner.pianoRoll.selectAllDocumentNotes())
      return true;
    if (auto *project = owner.getProject())
    {
      project->selectAllNotes();
      owner.pianoRoll.repaint();
    }
    return true;

  // View commands
  case CommandIDs::showSettings:
    owner.showSettings();
    return true;

  case CommandIDs::showAbout:
    owner.showAboutPopup();
    return true;

  case CommandIDs::showDeltaPitch:
  {
    bool newState = !owner.settingsManager->getShowDeltaPitch();
    owner.pianoRoll.setShowDeltaPitch(newState);
    owner.settingsManager->setShowDeltaPitch(newState);
    owner.settingsManager->saveConfig();
    owner.commandManager->commandStatusChanged();
    return true;
  }

  case CommandIDs::zoomFull:
    owner.zoomToFull();
    return true;

  case CommandIDs::showBasePitch:
  {
    bool newState = !owner.settingsManager->getShowBasePitch();
    owner.pianoRoll.setShowBasePitch(newState);
    owner.settingsManager->setShowBasePitch(newState);
    owner.settingsManager->saveConfig();
    owner.commandManager->commandStatusChanged();
    return true;
  }

  // Transport commands
  case CommandIDs::playPause:
    if (owner.isPlaying)
      owner.pause();
    else
      owner.play();
    return true;

  case CommandIDs::stop:
    owner.stop();
    return true;

  case CommandIDs::goToStart:
    if (auto *project = owner.getProject())
      owner.seek(std::max(0.0, project->getAudioData().timelineOffsetSeconds));
    return true;

  case CommandIDs::goToEnd:
    if (auto *project = owner.getProject())
    {
      owner.seek(project->getAudioData().getDuration());
    }
    return true;

  // Editing tools, Melodyne order. The key -> tool mapping lives in
  // editorToolForFunctionKey(), so F1..F6 and the icons cannot drift.
  case CommandIDs::activateMainTool:
  case CommandIDs::activatePitchTool:
  case CommandIDs::activateFormantTool:
  case CommandIDs::activateAmplitudeTool:
  case CommandIDs::activateTimingTool:
  case CommandIDs::activateSeparationTool:
  {
    const int key = info.commandID == CommandIDs::activateMainTool         ? juce::KeyPress::F1Key
                    : info.commandID == CommandIDs::activatePitchTool      ? juce::KeyPress::F2Key
                    : info.commandID == CommandIDs::activateFormantTool    ? juce::KeyPress::F3Key
                    : info.commandID == CommandIDs::activateAmplitudeTool  ? juce::KeyPress::F4Key
                    : info.commandID == CommandIDs::activateTimingTool     ? juce::KeyPress::F5Key
                                                                           : juce::KeyPress::F6Key;
    EditorTool tool = EditorTool::Main;
    if (owner.toolGroupEnabled && editorToolForFunctionKey(key, tool))
      owner.selectEditorTool(tool);
    return true;
  }

  case CommandIDs::cutNotes:
  case CommandIDs::copyNotes:
  case CommandIDs::pasteNotes:
    return true; // visible but inactive; the command manager never calls them

  case CommandIDs::correctPitch:
    owner.applyCorrectPitchMacro();
    return true;

  case CommandIDs::quantizeTime:
    owner.showQuantizeTimeMacroMenu(&owner.toolbar);
    return true;

  case CommandIDs::leveling:
    owner.showLevelingMacroMenu(&owner.toolbar);
    return true;

  case CommandIDs::deleteNotes:
    owner.pianoRoll.deleteSelection();
    return true;

  case CommandIDs::muteNotes:
    owner.pianoRoll.setMutedForNotes(owner.pianoRoll.getSelectedNotes(), true);
    return true;

  case CommandIDs::unmuteNotes:
    owner.pianoRoll.setMutedForNotes(owner.pianoRoll.getSelectedNotes(), false);
    return true;

  case CommandIDs::mergeNotes:
    owner.pianoRoll.mergeSelectedNotes();
    return true;

  case CommandIDs::resetPitch:
    owner.resetSelection(PianoRollComponent::NoteRestoreMode::Pitch);
    return true;

  case CommandIDs::resetFormant:
    owner.resetSelection(PianoRollComponent::NoteRestoreMode::Formant);
    return true;

  case CommandIDs::resetAmplitude:
    owner.resetSelection(PianoRollComponent::NoteRestoreMode::Amplitude);
    return true;

  case CommandIDs::resetTiming:
    owner.resetSelection(PianoRollComponent::NoteRestoreMode::Timing);
    return true;

  case CommandIDs::resetAllEdits:
    owner.resetSelection(PianoRollComponent::NoteRestoreMode::All);
    return true;

  default:
    return false;
  }
}

bool CommandController::keyPressed(const juce::KeyPress &key,
                                   juce::Component * /*originating*/)
{
  // All keyboard shortcuts are now handled by ApplicationCommandManager
  // This method is kept for potential future non-command keyboard handling
  juce::ignoreUnused(key);
  return false;
}
