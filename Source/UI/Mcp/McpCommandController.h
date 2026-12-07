// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"
#include "../MainComponent.h"

// The local MCP channel: the poll tick, the instance heartbeat and the
// request/response files (McpCommandController.cpp), plus the commands that
// read or animate the editor. Extracted from MainComponent.cpp without
// changing the protocol: same command names, same JSON shape, same ids, same
// error texts and the same undo semantics. MainComponent keeps the state.
// The state and debug handlers share this one class and live in
// McpStateHandlers.cpp.
class McpCommandController
{
public:
  explicit McpCommandController(MainComponent &owner) : owner(owner) {}
  // 0.5.0 (D-466): the heartbeat file belongs to this editor; remove it when
  // the editor goes away instead of leaving one file per session in %TEMP%.
  ~McpCommandController();

  void poll();
  void writeViewReport(juce::DynamicObject &out);
  void handleGuideDebug(MainComponent::McpCommandContext &ctx);
  void handleNotesDebug(MainComponent::McpCommandContext &ctx);
  void handleDumpCurve(MainComponent::McpCommandContext &ctx);
  void handleProbeAudio(MainComponent::McpCommandContext &ctx);
  void handleDumpAudio(MainComponent::McpCommandContext &ctx);
  void handleResetUiTrace(MainComponent::McpCommandContext &ctx);
  void handlePaintHistory(MainComponent::McpCommandContext &ctx);
  void handleUiState(MainComponent::McpCommandContext &ctx);

private:
  MainComponent &owner;

  JUCE_DECLARE_NON_COPYABLE(McpCommandController)
};
