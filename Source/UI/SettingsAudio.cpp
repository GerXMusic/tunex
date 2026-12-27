// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// Standalone audio hardware settings of the Motor tab (drivers, output
// device, sample rate, buffer and channels). Split from SettingsComponent.cpp
// by responsibility; behaviour unchanged.

#include "SettingsComponent.h"
#include <cmath>

namespace
{
constexpr int kFollowSystemOutputId = 1;

juce::String resolveDefaultOutputDeviceName(juce::AudioDeviceManager *deviceManager)
{
  if (deviceManager == nullptr)
    return {};
  auto *currentType = deviceManager->getCurrentDeviceTypeObject();
  if (currentType == nullptr)
    return {};
  auto devices = currentType->getDeviceNames(false);
  const int defaultIndex = currentType->getDefaultDeviceIndex(false);
  if (juce::isPositiveAndBelow(defaultIndex, devices.size()))
    return devices[defaultIndex];
  return devices.size() > 0 ? devices[0] : juce::String();
}
}
void SettingsComponent::updateAudioDeviceTypes()
{
  if (deviceManager == nullptr)
    return;

  const juce::ScopedValueSetter<bool> refreshingAudioUi(
      isRefreshingAudioControls, true);

  audioDeviceTypeComboBox.clear(juce::dontSendNotification);
  audioDeviceTypeOrder.clear();

  auto &types = deviceManager->getAvailableDeviceTypes();
  juce::AudioIODeviceType *asioType = nullptr;
  for (int i = 0; i < types.size(); ++i)
  {
    if (types[i]->getTypeName() == "ASIO")
    {
      asioType = types[i];
    }
    else
    {
      audioDeviceTypeOrder.add(types[i]);
    }
  }

  if (asioType != nullptr)
    audioDeviceTypeOrder.insert(0, asioType);

  for (int i = 0; i < audioDeviceTypeOrder.size(); ++i)
    audioDeviceTypeComboBox.addItem(
        audioDeviceTypeOrder[i]->getTypeName(), i + 1);

  if (auto *currentType = deviceManager->getCurrentDeviceTypeObject())
  {
    for (int i = 0; i < audioDeviceTypeOrder.size(); ++i)
    {
      if (audioDeviceTypeOrder[i] == currentType)
      {
        audioDeviceTypeComboBox.setSelectedId(i + 1,
                                              juce::dontSendNotification);
        break;
      }
    }
  }
  updateAudioOutputDevices(true);
}

void SettingsComponent::updateAudioOutputDevices(bool force)
{
  juce::ignoreUnused(force);
  if (deviceManager == nullptr)
    return;

  const juce::ScopedValueSetter<bool> refreshingAudioUi(
      isRefreshingAudioControls, true);

  auto *currentType = deviceManager->getCurrentDeviceTypeObject();
  if (currentType != nullptr)
  {
    auto devices = currentType->getDeviceNames(false); // false = output devices

    juce::String currentName;
    if (auto *audioDevice = deviceManager->getCurrentAudioDevice())
      currentName = audioDevice->getName();

    audioOutputComboBox.clear(juce::dontSendNotification);
    audioOutputComboBox.addItem(TR("settings.system_default"),
                                kFollowSystemOutputId);
    for (int i = 0; i < devices.size(); ++i)
      audioOutputComboBox.addItem(devices[i], i + 2);

    int targetId = kFollowSystemOutputId;
    if (!followSystemAudioOutput)
    {
      int preferredIdx = devices.indexOf(preferredAudioOutputDevice);
      if (preferredIdx >= 0)
      {
        targetId = preferredIdx + 2;
      }
      else
      {
        int currentIdx = devices.indexOf(currentName);
        if (currentIdx >= 0)
        {
          targetId = currentIdx + 2;
          preferredAudioOutputDevice = currentName;
        }
        else if (devices.size() > 0)
        {
          targetId = 2;
          preferredAudioOutputDevice = devices[0];
        }
        else
        {
          followSystemAudioOutput = true;
          targetId = kFollowSystemOutputId;
        }
      }
    }

    audioOutputComboBox.setSelectedId(targetId, juce::dontSendNotification);
    sampleRateComboBox.setEnabled(!followSystemAudioOutput);
    bufferSizeComboBox.setEnabled(!followSystemAudioOutput);
    outputChannelsComboBox.setEnabled(!followSystemAudioOutput);

    auto setup = deviceManager->getAudioDeviceSetup();
    int currentOutputChannels = 2;
    if (setup.useDefaultOutputChannels)
    {
      if (auto *audioDevice = deviceManager->getCurrentAudioDevice())
        currentOutputChannels =
            juce::jlimit(1, 2,
                         audioDevice->getActiveOutputChannels().countNumberOfSetBits());
    }
    else
    {
      currentOutputChannels =
          juce::jlimit(1, 2, setup.outputChannels.countNumberOfSetBits());
    }
    outputChannelsComboBox.setSelectedId(currentOutputChannels,
                                         juce::dontSendNotification);
  }

  updateSampleRates();
  updateBufferSizes();
}

void SettingsComponent::updateSampleRates()
{
  if (deviceManager == nullptr)
    return;

  const juce::ScopedValueSetter<bool> refreshingAudioUi(
      isRefreshingAudioControls, true);

  sampleRateComboBox.clear(juce::dontSendNotification);
  if (auto *device = deviceManager->getCurrentAudioDevice())
  {
    auto rates = device->getAvailableSampleRates();
    double currentRate = device->getCurrentSampleRate();
    for (int i = 0; i < rates.size(); ++i)
    {
      sampleRateComboBox.addItem(
          juce::String(static_cast<int>(rates[i])) + " Hz", i + 1);
      if (std::abs(rates[i] - currentRate) < 1.0)
        sampleRateComboBox.setSelectedId(i + 1, juce::dontSendNotification);
    }
  }
  else
  {
    auto setup = deviceManager->getAudioDeviceSetup();
    if (setup.sampleRate > 0.0)
    {
      sampleRateComboBox.addItem(
          juce::String(static_cast<int>(setup.sampleRate)) + " Hz", 1);
      sampleRateComboBox.setSelectedId(1, juce::dontSendNotification);
    }
  }
}

void SettingsComponent::updateBufferSizes()
{
  if (deviceManager == nullptr)
    return;

  const juce::ScopedValueSetter<bool> refreshingAudioUi(
      isRefreshingAudioControls, true);

  bufferSizeComboBox.clear(juce::dontSendNotification);
  if (auto *device = deviceManager->getCurrentAudioDevice())
  {
    auto sizes = device->getAvailableBufferSizes();
    int currentSize = device->getCurrentBufferSizeSamples();
    for (int i = 0; i < sizes.size(); ++i)
    {
      bufferSizeComboBox.addItem(juce::String(sizes[i]) + " samples", i + 1);
      if (sizes[i] == currentSize)
        bufferSizeComboBox.setSelectedId(i + 1, juce::dontSendNotification);
    }
  }
  else
  {
    auto setup = deviceManager->getAudioDeviceSetup();
    if (setup.bufferSize > 0)
    {
      bufferSizeComboBox.addItem(juce::String(setup.bufferSize) + " samples", 1);
      bufferSizeComboBox.setSelectedId(1, juce::dontSendNotification);
    }
  }
}

void SettingsComponent::applyAudioSettings()
{
  if (deviceManager == nullptr)
    return;

  auto setup = deviceManager->getAudioDeviceSetup();
  const auto originalSetup = setup;
  followSystemAudioOutput =
      (audioOutputComboBox.getSelectedId() == kFollowSystemOutputId);

  juce::String targetOutputName;
  if (followSystemAudioOutput)
  {
    targetOutputName = resolveDefaultOutputDeviceName(deviceManager);

    if (targetOutputName.isEmpty())
    {
      if (auto *audioDevice = deviceManager->getCurrentAudioDevice())
        targetOutputName = audioDevice->getName();
    }
  }
  else
  {
    if (audioOutputComboBox.getSelectedId() > kFollowSystemOutputId)
      targetOutputName = audioOutputComboBox.getText();
    else
      targetOutputName = preferredAudioOutputDevice;

    if (targetOutputName.isNotEmpty())
      preferredAudioOutputDevice = targetOutputName;
  }

  if (targetOutputName.isEmpty())
  {
    auto initError = deviceManager->initialiseWithDefaultDevices(0, 2);
    if (initError.isNotEmpty())
    {
      return;
    }

    followSystemAudioOutput = true;
    updateAudioOutputDevices(true);
    return;
  }

  const bool outputDeviceChanged = (setup.outputDeviceName != targetOutputName);
  setup.outputDeviceName = targetOutputName;
  const bool useDefaultOutputChannels = followSystemAudioOutput || outputDeviceChanged;

  // When following system default or switching output device, let JUCE pick a
  // valid sample-rate/buffer pair for the destination device.
  if (followSystemAudioOutput || outputDeviceChanged)
  {
    setup.sampleRate = 0.0;
    setup.bufferSize = 0;
  }
  else if (auto *device = deviceManager->getCurrentAudioDevice())
  {
    auto rates = device->getAvailableSampleRates();
    int rateIdx = sampleRateComboBox.getSelectedId() - 1;
    if (rateIdx >= 0 && rateIdx < rates.size())
      setup.sampleRate = rates[rateIdx];

    auto sizes = device->getAvailableBufferSizes();
    int sizeIdx = bufferSizeComboBox.getSelectedId() - 1;
    if (sizeIdx >= 0 && sizeIdx < sizes.size())
      setup.bufferSize = sizes[sizeIdx];
  }

  if (useDefaultOutputChannels)
  {
    setup.useDefaultOutputChannels = true;
    setup.outputChannels.clear();
  }
  else
  {
    setup.useDefaultOutputChannels = false;
    const int channels = juce::jlimit(1, 2, outputChannelsComboBox.getSelectedId());
    setup.outputChannels.setRange(0, channels, true);
  }

  if (setup == originalSetup)
  {
    // The device itself is unchanged, but "System Default" vs. a pinned device
    // may have flipped, so the selection still needs storing.
    persistAudioDeviceSettings();
    return;
  }

  auto error = deviceManager->setAudioDeviceSetup(setup, true);
  if (error.isNotEmpty() && (setup.sampleRate != 0.0 || setup.bufferSize != 0))
  {
    auto fallback = setup;
    fallback.sampleRate = 0.0;
    fallback.bufferSize = 0;
    fallback.useDefaultOutputChannels = true;
    fallback.outputChannels.clear();
    error = deviceManager->setAudioDeviceSetup(fallback, true);
  }

  if (error.isNotEmpty())
  {
    updateAudioOutputDevices(true);
    return;
  }

  persistAudioDeviceSettings();

  updateAudioOutputDevices(true);
}

void SettingsComponent::persistAudioDeviceSettings()
{
  // Before loadSettings() the members still hold defaults, which would clobber
  // the stored selection.
  if (settingsManager == nullptr || pluginMode || deviceManager == nullptr ||
      !hasLoadedSettings)
    return;

  settingsManager->setFollowSystemAudioOutput(followSystemAudioOutput);
  settingsManager->setPreferredAudioOutputDevice(preferredAudioOutputDevice);

  // Store the selection even when the device failed to open: picking JACK
  // with no server running is still a deliberate choice, and it should be
  // honoured on the next launch (when a server may well be up). Recovering
  // from a driver that cannot open is initializeAudio()'s job, and it leaves
  // the stored preference alone.
  if (auto state = deviceManager->createStateXml())
    settingsManager->setAudioDeviceState(state->toString());

  settingsManager->saveConfig();
}

void SettingsComponent::syncToSystemOutputIfNeeded()
{
  if (!followSystemAudioOutput || deviceManager == nullptr)
    return;

  const auto targetOutputName = resolveDefaultOutputDeviceName(deviceManager);
  if (targetOutputName.isEmpty())
    return;

  juce::String currentName;
  if (auto *audioDevice = deviceManager->getCurrentAudioDevice())
    currentName = audioDevice->getName();
  if (currentName == targetOutputName)
    return;

  auto setup = deviceManager->getAudioDeviceSetup();
  setup.outputDeviceName = targetOutputName;
  setup.sampleRate = 0.0;
  setup.bufferSize = 0;
  setup.useDefaultOutputChannels = true;
  setup.outputChannels.clear();

  auto error = deviceManager->setAudioDeviceSetup(setup, true);
  if (error.isNotEmpty())
  {
    auto initError = deviceManager->initialiseWithDefaultDevices(0, 2);
    juce::ignoreUnused(initError);
  }
}




