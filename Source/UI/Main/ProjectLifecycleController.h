// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"

class MainComponent;
class Project;

// Saving, analysis and project (de)serialization. Moved out of
// MainComponent.cpp; the document still lives in EditorController/Project and
// the JSON format, the flush-before-save rule and undo are untouched.
class ProjectLifecycleController
{
public:
  explicit ProjectLifecycleController(MainComponent &owner) : owner(owner) {}

  void saveProject(bool saveAs = false);
  void analyzeAudio();
  void analyzeAudio(
      Project &targetProject,
      const std::function<void(double, const juce::String &)> &onProgress,
      std::function<void()> onComplete = nullptr);
  juce::String serializeProjectJson() const;
  bool restoreProjectJson(const juce::String &json);
  bool restoreProjectSnapshot(const Project &snapshot);
  void restoreProjectPresentation();

private:
  MainComponent &owner;

  JUCE_DECLARE_NON_COPYABLE(ProjectLifecycleController)
};
