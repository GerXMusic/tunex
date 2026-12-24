#pragma once

#include "../../Audio/PitchDetectorType.h"
#include "../../Models/SynthesisEngineType.h"
#include "../../Audio/Vocoder.h"
#include "../../Models/ProjectDefaults.h"
#include "../../JuceHeader.h"
#include "ExportSettings.h"
#include "../Core/PlatformPaths.h"
#include <functional>

/**
 * Manages application settings and configuration persistence.
 */
class SettingsManager
{
public:
  SettingsManager();
  ~SettingsManager() = default;

  void setVocoder(Vocoder *v) { vocoder = v; }

  void loadSettings();
  void applySettings();
  juce::String getDevice() const { return device; }
  void setDevice(const juce::String &d)
  {
    device = d;
    hasStoredDeviceSetting = true;
  }
  bool hasStoredDevice() const { return hasStoredDeviceSetting; }
  int getThreads() const { return threads; }
  void setThreads(int t) { threads = t; }
  PitchDetectorType getPitchDetectorType() const { return pitchDetectorType; }
  void setPitchDetectorType(PitchDetectorType t) { pitchDetectorType = t; }
  SynthesisEngineType getSynthesisEngineType() const { return synthesisEngineType; }
  void setSynthesisEngineType(SynthesisEngineType t) { synthesisEngineType = t; }
  // Resolved, not raw: with nothing stored this is the provider's default
  // device, which is not always device 0 (see GpuDeviceList).
  int getGPUDeviceId() const;
  void setGPUDeviceId(int id)
  {
    gpuDeviceId = id;
    hasStoredGpuDeviceIdSetting = true;
  }
  bool hasStoredGpuDeviceId() const { return hasStoredGpuDeviceIdSetting; }
  juce::String getLanguage() const { return language; }
  void setLanguage(const juce::String &lang) { language = lang; }

  // Config (config.json - window state, last file)
  void loadConfig();
  void saveConfig();
  void setLastFilePath(const juce::File &file) { lastFilePath = file; }
  juce::File getLastFilePath() const { return lastFilePath; }
  void setRecentFiles(const juce::StringArray &files) { recentFiles = files; }
  const juce::StringArray &getRecentFiles() const { return recentFiles; }
  void setWindowSize(int w, int h)
  {
    windowWidth = w;
    windowHeight = h;
  }
  int getWindowWidth() const { return windowWidth; }
  int getWindowHeight() const { return windowHeight; }
  bool getFollowSystemAudioOutput() const { return followSystemAudioOutput; }
  void setFollowSystemAudioOutput(bool follow)
  {
    followSystemAudioOutput = follow;
  }
  juce::String getPreferredAudioOutputDevice() const
  {
    return preferredAudioOutputDevice;
  }
  void setPreferredAudioOutputDevice(const juce::String &name)
  {
    preferredAudioOutputDevice = name;
  }
  // Serialised juce::AudioDeviceManager state (device type, device names,
  // sample rate, buffer size). Restored at launch so the standalone app comes
  // back on the device the user picked, not the platform default.
  juce::String getAudioDeviceState() const { return audioDeviceState; }
  void setAudioDeviceState(const juce::String &xml) { audioDeviceState = xml; }
  double getUiBrightnessPercent() const { return uiBrightnessPercent; }
  void setUiBrightnessPercent(double percent)
  {
    uiBrightnessPercent = juce::jlimit(75.0, 200.0, percent);
  }
  // D-452: global visual height of the note waveforms, 100 = default.
  double getWaveformHeightPercent() const { return waveformHeightPercent; }
  void setWaveformHeightPercent(double percent)
  {
    waveformHeightPercent = juce::jlimit(25.0, 400.0, percent);
  }
  bool getLiveAuditionEnabled() const { return liveAuditionEnabled; }
  void setLiveAuditionEnabled(bool enabled) { liveAuditionEnabled = enabled; }
  // 0.4.0 (V2): short vocal preview when one note is explicitly selected.
  // Independent of the drag/key auditions and off by default.
  bool getSelectionAuditionEnabled() const { return selectionAuditionEnabled; }
  void setSelectionAuditionEnabled(bool enabled) { selectionAuditionEnabled = enabled; }
  // Basic / Advanced editor mode (gui-decision.md §1). Persisted as "advanced".
  bool getAdvancedEditorMode() const { return advancedEditorMode; }
  void setAdvancedEditorMode(bool advanced) { advancedEditorMode = advanced; }

  // 0.6.4 settings (General / Engine / Themes / Shortcuts).
  bool getSolfegeNaming() const { return solfegeNaming; }
  void setSolfegeNaming(bool enabled) { solfegeNaming = enabled; }
  bool getPianoKeyAuditionEnabled() const { return pianoKeyAuditionEnabled; }
  void setPianoKeyAuditionEnabled(bool enabled)
  {
    pianoKeyAuditionEnabled = enabled;
  }
  int getPitchReferenceHz() const { return pitchReferenceHz; }
  void setPitchReferenceHz(int hz)
  {
    pitchReferenceHz = juce::jlimit(420, 450, hz);
    ProjectDefaults::pitchReferenceHz() = pitchReferenceHz;
  }
  int getDefaultGridDivision() const { return defaultGridDivision; }
  void setDefaultGridDivision(int division)
  {
    if (ProjectDefaults::isValidGridDivision(division))
    {
      defaultGridDivision = division;
      ProjectDefaults::gridDivision() = division;
    }
  }
  int getThemeMode() const { return themeMode; }
  void setThemeMode(int mode) { themeMode = juce::jlimit(0, 2, mode); }
  int getAccentHue() const { return accentHue; }
  void setAccentHue(int hue) { accentHue = juce::jlimit(0, 7, hue); }
  // 0.6.8: live theme grading faders, centred at 0 (no change).
  int getThemeSaturation() const { return themeSaturation; }
  void setThemeSaturation(int value)
  {
    themeSaturation = juce::jlimit(-100, 100, value);
  }
  int getThemeContrast() const { return themeContrast; }
  void setThemeContrast(int value)
  {
    themeContrast = juce::jlimit(-100, 100, value);
  }
  int getThemeBrightness() const { return themeBrightness; }
  void setThemeBrightness(int value)
  {
    themeBrightness = juce::jlimit(-100, 100, value);
  }
  const juce::String &getShortcutMapJson() const { return shortcutMapJson; }
  void setShortcutMapJson(const juce::String &json) { shortcutMapJson = json; }

  const std::optional<ExportHelper::ExportSettings> &getExportSettings() const
  {
    return exportSettings;
  }
  void setExportSettings(const ExportHelper::ExportSettings &settings)
  {
    exportSettings = settings;
  }

  // View settings
  bool getOverviewVisible() const { return overviewVisible; }
  void setOverviewVisible(bool visible) { overviewVisible = visible; }
  // ARA editor: Track mode (whole track) vs Clip mode (selected clip's source).
  bool getTrackViewMode() const { return trackViewMode; }
  void setTrackViewMode(bool track) { trackViewMode = track; }
  // Track list: colour rows with the DAW's track colour, or the default.
  bool getUseDawTrackColour() const { return useDawTrackColour; }
  void setUseDawTrackColour(bool use) { useDawTrackColour = use; }
  void setShowDeltaPitch(bool show) { showDeltaPitch = show; }
  void setShowBasePitch(bool show) { showBasePitch = show; }
  void setShowSegmentsDebug(bool show) { showSegmentsDebug = show; }
  void setShowGameValuesDebug(bool show) { showGameValuesDebug = show; }
  void setShowNoteFramesDebug(bool show) { showNoteFramesDebug = show; }
  void setShowUvInterpolationDebug(bool show) { showUvInterpolationDebug = show; }
  void setShowActualF0Debug(bool show) { showActualF0Debug = show; }
  void setShowCleanedF0Debug(bool show) { showCleanedF0Debug = show; }
  void setShowVocoderF0Debug(bool show) { showVocoderF0Debug = show; }
  bool getShowDeltaPitch() const { return showDeltaPitch; }
  bool getShowBasePitch() const { return showBasePitch; }
  bool getShowSegmentsDebug() const { return showSegmentsDebug; }
  bool getShowGameValuesDebug() const { return showGameValuesDebug; }
  bool getShowNoteFramesDebug() const { return showNoteFramesDebug; }
  bool getShowUvInterpolationDebug() const { return showUvInterpolationDebug; }
  bool getShowActualF0Debug() const { return showActualF0Debug; }
  bool getShowCleanedF0Debug() const { return showCleanedF0Debug; }
  bool getShowVocoderF0Debug() const { return showVocoderF0Debug; }

  // Callbacks
  std::function<void()> onSettingsChanged;

private:
  static juce::File getSettingsFile();
  static juce::File getConfigFile();

  Vocoder *vocoder = nullptr;

  // Settings
  juce::String device = "CPU";
  bool hasStoredDeviceSetting = false;
  int threads = 0;
  PitchDetectorType pitchDetectorType = PitchDetectorType::FCPE;
  SynthesisEngineType synthesisEngineType = defaultSynthesisEngineType();
  int gpuDeviceId = 0;
  bool hasStoredGpuDeviceIdSetting = false;
  // "auto" follows the system language until the user picks one.
  juce::String language = "auto";

  // Config
  std::optional<ExportHelper::ExportSettings> exportSettings;
  juce::File lastFilePath;
  juce::StringArray recentFiles;
  int windowWidth = 1000;
  int windowHeight = 628;
  bool overviewVisible = false;
  // ARA starts in Track mode unless the user saved a different preference.
  bool trackViewMode = true;
  bool useDawTrackColour = true;
  bool showDeltaPitch = true;
  bool showBasePitch = false;
  bool showSegmentsDebug = false;
  bool showGameValuesDebug = false;
  bool showNoteFramesDebug = false;
  bool showUvInterpolationDebug = false;
  bool showActualF0Debug = false;
  bool showCleanedF0Debug = false;
  bool showVocoderF0Debug = false;
  bool followSystemAudioOutput = true;
  juce::String preferredAudioOutputDevice;
  juce::String audioDeviceState;
  double uiBrightnessPercent = 100.0;
  double waveformHeightPercent = 100.0;
  bool liveAuditionEnabled = false;
  bool selectionAuditionEnabled = false;
  bool advancedEditorMode = false;
  bool solfegeNaming = false;
  bool pianoKeyAuditionEnabled = true;
  int pitchReferenceHz = 440;
  int defaultGridDivision = 4; // TimelineGridDivision::Quarter
  int themeMode = 0;           // 0 dark, 1 light, 2 grey
  int accentHue = 0;           // 0 blue .. 7 yellow
  int themeSaturation = 0;     // -100..100, 0 = original palette
  int themeContrast = 0;
  int themeBrightness = 0;
  juce::String shortcutMapJson;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SettingsManager)
};
