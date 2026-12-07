// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"
#include "../../Models/Project.h"

// D-470 (0.5.1): request/response envelope of the local MCP channel. It lived
// inside MainComponent (T1) and kept the header at the 1.000-line edge. The
// handlers stay members of MainComponent: their bodies use its editor state.
// MainComponent keeps the nested name `McpCommandContext` as an alias, so the
// dispatch table and the handlers do not change.
struct McpCommandContext
{
  const juce::var &request;
  juce::DynamicObject &response;
  Project *project;
};
