// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"

// The local MCP channel's control directory and its atomic JSON write.
// They were two helpers private to MainComponent.cpp; the channel and the
// editor both use them, so both see the same directory and the same write.
inline juce::File getMcpControlDirectory()
{
  auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                 .getChildFile("tunex-mcp");
  dir.createDirectory();
  return dir;
}

inline bool writeMcpJsonAtomically(const juce::File &file, const juce::var &value)
{
  const auto temporary = file.getSiblingFile(file.getFileName() + ".tmp");
  if (!temporary.replaceWithText(juce::JSON::toString(value)))
    return false;
  if (file.existsAsFile())
    file.deleteFile();
  return temporary.moveFileTo(file);
}
