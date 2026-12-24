#include "../../Utils/Settings/SettingsManager.h"
#include "ExportHelper.h"
#include "../../Utils/Core/AppLogger.h"
#include "../GpuDeviceList.h"
#include "../../Models/ProjectDefaults.h"

SettingsManager::SettingsManager()
{
  loadSettings();
  loadConfig();
}

juce::File SettingsManager::getSettingsFile()
{
  return PlatformPaths::getConfigDirectory().getChildFile("settings.xml");
}

juce::File SettingsManager::getConfigFile()
{
  return PlatformPaths::getConfigFile("config.json");
}

void SettingsManager::loadSettings()
{
  auto configFile = getConfigFile();
  if (configFile.existsAsFile())
    return;

  auto settingsFile = getSettingsFile();
  if (!settingsFile.existsAsFile())
    return;

  auto xml = juce::XmlDocument::parse(settingsFile);
  if (xml == nullptr)
    return;

  if (xml->hasAttribute("device"))
  {
    device = xml->getStringAttribute("device", device);
    hasStoredDeviceSetting = true;
  }
  threads = xml->getIntAttribute("threads", threads);

  juce::String pitchDetectorStr = xml->getStringAttribute(
      "pitchDetector", pitchDetectorTypeToString(pitchDetectorType));
  pitchDetectorType = stringToPitchDetectorType(pitchDetectorStr);

  juce::String synthesisEngineStr = xml->getStringAttribute(
      "synthesisEngine", synthesisEngineTypeToString(synthesisEngineType));
  synthesisEngineType = synthesisEngineTypeForSavedPreference(
      stringToSynthesisEngineType(synthesisEngineStr));

  if (xml->hasAttribute("gpuDeviceId"))
  {
    gpuDeviceId = xml->getIntAttribute("gpuDeviceId", gpuDeviceId);
    hasStoredGpuDeviceIdSetting = true;
  }
  language = xml->getStringAttribute("language", language);

  saveConfig();
}

int SettingsManager::getGPUDeviceId() const
{
  // Until the user picks a device, follow the provider's own default. Doing it
  // here rather than at load time keeps it correct when the execution device
  // changes, and keeps "unset" out of the config file.
  // 0.6.8: clamp stale indices after DXGI deduplication (one physical GPU can
  // appear twice through a virtual display adapter).
  const auto names = GpuDeviceList::getDeviceNames(device);
  const int maxId = juce::jmax(0, names.size() - 1);
  if (hasStoredGpuDeviceIdSetting)
    return juce::jlimit(0, maxId, gpuDeviceId);

  return juce::jlimit(0, maxId, GpuDeviceList::getDefaultDeviceIndex(device));
}

void SettingsManager::applySettings()
{
  loadConfig();

  if (vocoder)
  {
    vocoder->setExecutionDevice(device);
    vocoder->setExecutionDeviceId(getGPUDeviceId());
    if (vocoder->isLoaded())
      vocoder->reloadModel();
  }

  if (onSettingsChanged)
    onSettingsChanged();
}

void SettingsManager::loadConfig()
{
  auto configFile = getConfigFile();

  if (configFile.existsAsFile())
  {
    auto configText = configFile.loadFileAsString();
    auto config = juce::JSON::parse(configText);

    if (config.isObject())
    {
      auto configObj = config.getDynamicObject();
      if (configObj)
      {
        if (configObj->hasProperty("device"))
        {
          device = configObj->getProperty("device").toString();
          hasStoredDeviceSetting = true;
        }

        if (configObj->hasProperty("threads"))
          threads = static_cast<int>(configObj->getProperty("threads"));

        if (configObj->hasProperty("pitchDetector"))
        {
          auto pitchDetectorStr =
              configObj->getProperty("pitchDetector").toString();
          pitchDetectorType = stringToPitchDetectorType(pitchDetectorStr);
        }

        if (configObj->hasProperty("synthesisEngine"))
        {
          auto synthesisEngineStr =
              configObj->getProperty("synthesisEngine").toString();
          synthesisEngineType = synthesisEngineTypeForSavedPreference(
              stringToSynthesisEngineType(synthesisEngineStr));
        }

        if (configObj->hasProperty("gpuDeviceId"))
        {
          gpuDeviceId = static_cast<int>(configObj->getProperty("gpuDeviceId"));
          hasStoredGpuDeviceIdSetting = true;
        }

        if (configObj->hasProperty("language"))
          language = configObj->getProperty("language").toString();

        if (auto *savedExport = configObj->getProperty("exportSettings").getDynamicObject())
        {
          ExportHelper::ExportSettings settings;
          const auto format = savedExport->getProperty("format").toString();
          if (format == "flac")
            settings.format = ExportHelper::ExportFormat::flac;
          else if (format == "aiff")
            settings.format = ExportHelper::ExportFormat::aiff;
          else if (format == "ogg")
            settings.format = ExportHelper::ExportFormat::ogg;

          const int sampleRate = static_cast<int>(savedExport->getProperty("sampleRate"));
          if (sampleRate == 22050 || sampleRate == 32000 ||
              sampleRate == 44100 || sampleRate == 48000)
            settings.sampleRate = sampleRate;
          const int bitDepth = static_cast<int>(savedExport->getProperty("bitDepth"));
          if (bitDepth == 16 || bitDepth == 24 || bitDepth == 32)
            settings.bitsPerSample = bitDepth;
          const int channels = static_cast<int>(savedExport->getProperty("channels"));
          if (channels == 1 || channels == 2)
            settings.channels = channels;
          exportSettings = settings;
        }

        auto lastFile = configObj->getProperty("lastFile").toString();
        if (lastFile.isNotEmpty())
          lastFilePath = juce::File(lastFile);

        if (configObj->hasProperty("recentFiles"))
        {
          auto recentVar = configObj->getProperty("recentFiles");
          if (recentVar.isArray())
          {
            recentFiles.clear();
            for (int i = 0; i < recentVar.size(); ++i)
            {
              auto path = recentVar[i].toString();
              if (path.isNotEmpty())
                recentFiles.add(path);
            }
          }
        }

        if (configObj->hasProperty("windowWidth"))
          windowWidth = static_cast<int>(configObj->getProperty("windowWidth"));
        if (configObj->hasProperty("windowHeight"))
          windowHeight =
              static_cast<int>(configObj->getProperty("windowHeight"));
        if (configObj->hasProperty("showDeltaPitch"))
          showDeltaPitch =
              static_cast<bool>(configObj->getProperty("showDeltaPitch"));
        if (configObj->hasProperty("showBasePitch"))
          showBasePitch =
              static_cast<bool>(configObj->getProperty("showBasePitch"));
        if (configObj->hasProperty("showSegmentsDebug"))
          showSegmentsDebug =
              static_cast<bool>(configObj->getProperty("showSegmentsDebug"));
        if (configObj->hasProperty("showGameValuesDebug"))
          showGameValuesDebug =
              static_cast<bool>(configObj->getProperty("showGameValuesDebug"));
        // Backward compatibility: read old key name
        else if (configObj->hasProperty("showSomeValuesDebug"))
          showGameValuesDebug =
              static_cast<bool>(configObj->getProperty("showSomeValuesDebug"));
        if (configObj->hasProperty("showNoteFramesDebug"))
          showNoteFramesDebug =
              static_cast<bool>(configObj->getProperty("showNoteFramesDebug"));
        if (configObj->hasProperty("showUvInterpolationDebug"))
          showUvInterpolationDebug =
              static_cast<bool>(configObj->getProperty("showUvInterpolationDebug"));
        if (configObj->hasProperty("showActualF0Debug"))
          showActualF0Debug =
              static_cast<bool>(configObj->getProperty("showActualF0Debug"));
        if (configObj->hasProperty("showCleanedF0Debug"))
          showCleanedF0Debug =
              static_cast<bool>(configObj->getProperty("showCleanedF0Debug"));
        if (configObj->hasProperty("showVocoderF0Debug"))
          showVocoderF0Debug =
              static_cast<bool>(configObj->getProperty("showVocoderF0Debug"));
        if (configObj->hasProperty("followSystemAudioOutput"))
          followSystemAudioOutput =
              static_cast<bool>(configObj->getProperty("followSystemAudioOutput"));
        if (configObj->hasProperty("preferredAudioOutputDevice"))
          preferredAudioOutputDevice =
              configObj->getProperty("preferredAudioOutputDevice").toString();
        if (configObj->hasProperty("audioDeviceState"))
          audioDeviceState =
              configObj->getProperty("audioDeviceState").toString();
        if (configObj->hasProperty("uiBrightnessPercent"))
          uiBrightnessPercent = juce::jlimit(
              75.0, 200.0,
              static_cast<double>(configObj->getProperty("uiBrightnessPercent")));
        if (configObj->hasProperty("waveformHeightPercent"))
          waveformHeightPercent = juce::jlimit(
              25.0, 400.0,
              static_cast<double>(configObj->getProperty("waveformHeightPercent")));
        if (configObj->hasProperty("overviewVisible"))
          overviewVisible =
              static_cast<bool>(configObj->getProperty("overviewVisible"));
        if (configObj->hasProperty("trackViewMode"))
          trackViewMode =
              static_cast<bool>(configObj->getProperty("trackViewMode"));
        if (configObj->hasProperty("useDawTrackColour"))
          useDawTrackColour =
              static_cast<bool>(configObj->getProperty("useDawTrackColour"));
        if (configObj->hasProperty("liveAuditionEnabled"))
          liveAuditionEnabled =
              static_cast<bool>(configObj->getProperty("liveAuditionEnabled"));
        if (configObj->hasProperty("selectionAuditionEnabled"))
          selectionAuditionEnabled =
              static_cast<bool>(configObj->getProperty("selectionAuditionEnabled"));
        if (configObj->hasProperty("advancedEditorMode"))
          advancedEditorMode =
              static_cast<bool>(configObj->getProperty("advancedEditorMode"));
        if (configObj->hasProperty("solfegeNaming"))
          solfegeNaming =
              static_cast<bool>(configObj->getProperty("solfegeNaming"));
        if (configObj->hasProperty("pianoKeyAuditionEnabled"))
          pianoKeyAuditionEnabled =
              static_cast<bool>(configObj->getProperty("pianoKeyAuditionEnabled"));
        if (configObj->hasProperty("pitchReferenceHz"))
          pitchReferenceHz = juce::jlimit(
              420, 450,
              static_cast<int>(configObj->getProperty("pitchReferenceHz")));
        if (configObj->hasProperty("defaultGridDivision"))
        {
          const int grid = static_cast<int>(
              configObj->getProperty("defaultGridDivision"));
          defaultGridDivision = ProjectDefaults::isValidGridDivision(grid)
                                    ? grid
                                    : 4;
        }
        ProjectDefaults::pitchReferenceHz() = pitchReferenceHz;
        ProjectDefaults::gridDivision() = defaultGridDivision;
        if (configObj->hasProperty("themeMode"))
          themeMode = juce::jlimit(
              0, 2, static_cast<int>(configObj->getProperty("themeMode")));
        if (configObj->hasProperty("accentHue"))
          accentHue = juce::jlimit(
              0, 7, static_cast<int>(configObj->getProperty("accentHue")));
        if (configObj->hasProperty("themeSaturation"))
          themeSaturation = juce::jlimit(
              -100, 100, static_cast<int>(configObj->getProperty("themeSaturation")));
        if (configObj->hasProperty("themeContrast"))
          themeContrast = juce::jlimit(
              -100, 100, static_cast<int>(configObj->getProperty("themeContrast")));
        if (configObj->hasProperty("themeBrightness"))
          themeBrightness = juce::jlimit(
              -100, 100, static_cast<int>(configObj->getProperty("themeBrightness")));
        if (configObj->hasProperty("shortcutMap"))
          shortcutMapJson = configObj->getProperty("shortcutMap").toString();
      }
    }
  }
}

void SettingsManager::saveConfig()
{
  auto configFile = getConfigFile();

  juce::DynamicObject::Ptr config = new juce::DynamicObject();

  config->setProperty("device", device);
  config->setProperty("threads", threads);
  config->setProperty("pitchDetector",
                      pitchDetectorTypeToString(pitchDetectorType));
  config->setProperty("synthesisEngine",
                      synthesisEngineTypeToString(synthesisEngineType));
  if (hasStoredGpuDeviceIdSetting)
    config->setProperty("gpuDeviceId", gpuDeviceId);
  config->setProperty("language", language);

  if (lastFilePath.existsAsFile())
    config->setProperty("lastFile", lastFilePath.getFullPathName());

  if (!recentFiles.isEmpty())
  {
    juce::Array<juce::var> recentArray;
    for (const auto &path : recentFiles)
      recentArray.add(path);
    config->setProperty("recentFiles", recentArray);
  }

  config->setProperty("windowWidth", windowWidth);
  config->setProperty("windowHeight", windowHeight);
  config->setProperty("overviewVisible", overviewVisible);
  config->setProperty("trackViewMode", trackViewMode);
  config->setProperty("useDawTrackColour", useDawTrackColour);
  config->setProperty("showDeltaPitch", showDeltaPitch);
  config->setProperty("showBasePitch", showBasePitch);
  config->setProperty("showSegmentsDebug", showSegmentsDebug);
  config->setProperty("showGameValuesDebug", showGameValuesDebug);
  config->setProperty("showNoteFramesDebug", showNoteFramesDebug);
  config->setProperty("showUvInterpolationDebug", showUvInterpolationDebug);
  config->setProperty("showActualF0Debug", showActualF0Debug);
  config->setProperty("showCleanedF0Debug", showCleanedF0Debug);
  config->setProperty("showVocoderF0Debug", showVocoderF0Debug);
  config->setProperty("followSystemAudioOutput", followSystemAudioOutput);
  config->setProperty("preferredAudioOutputDevice", preferredAudioOutputDevice);
  config->setProperty("audioDeviceState", audioDeviceState);
  config->setProperty("uiBrightnessPercent", uiBrightnessPercent);
  config->setProperty("waveformHeightPercent", waveformHeightPercent);
  config->setProperty("liveAuditionEnabled", liveAuditionEnabled);
  config->setProperty("selectionAuditionEnabled", selectionAuditionEnabled);
  config->setProperty("advancedEditorMode", advancedEditorMode);
  config->setProperty("solfegeNaming", solfegeNaming);
  config->setProperty("pianoKeyAuditionEnabled", pianoKeyAuditionEnabled);
  config->setProperty("pitchReferenceHz", pitchReferenceHz);
  config->setProperty("defaultGridDivision", defaultGridDivision);
  config->setProperty("themeMode", themeMode);
  config->setProperty("accentHue", accentHue);
  config->setProperty("themeSaturation", themeSaturation);
  config->setProperty("themeContrast", themeContrast);
  config->setProperty("themeBrightness", themeBrightness);
  if (shortcutMapJson.isNotEmpty())
    config->setProperty("shortcutMap", shortcutMapJson);

  if (exportSettings)
  {
    juce::DynamicObject::Ptr savedExport = new juce::DynamicObject();
    savedExport->setProperty("format", ExportHelper::getFormatExtension(exportSettings->format));
    savedExport->setProperty("sampleRate", exportSettings->sampleRate);
    savedExport->setProperty("bitDepth", exportSettings->bitsPerSample);
    savedExport->setProperty("channels", exportSettings->channels);
    config->setProperty("exportSettings", juce::var(savedExport.get()));
  }

  juce::String jsonText = juce::JSON::toString(juce::var(config.get()));
  configFile.replaceWithText(jsonText);
}
