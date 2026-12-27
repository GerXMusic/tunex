// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
//
// Regression: a PSOLA pass must not load the vocoder model. Before the fix
// EditorController::runIncrementalPass waited for vocoder->isReady() before
// looking at the plan, so PSOLA editing loaded the neural weights (or failed
// when the model was missing).

#include "../Source/Audio/EditorController.h"
#include "../Source/Audio/Vocoder.h"
#include "../Source/UI/Main/RenderState.h"
#include "SyntheticRenderHarness.h"
#include "TestAssert.h"

#include <atomic>
#include <iostream>

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;

    EditorController controller(false);
    auto &project = *controller.getProject();
    project = synthetic::makeProject(synthetic::Score::threeNotes());
    project.setSynthesisEngine(SynthesisEngineType::Psola);
    controller.setSynthesisEngineType(SynthesisEngineType::Psola);
    for (auto &note : project.getNotes())
        note.markDirty();
    project.setF0DirtyRange(
        0, static_cast<int>(project.getAudioData().melSpectrogram.size()));

    std::atomic<bool> pendingRerun{false};
    bool done = false;
    bool ok = false;
    controller.resynthesizeIncrementalAsync(
        project, nullptr,
        [&](bool success)
        {
            done = true;
            ok = success;
        },
        pendingRerun, false);

    const double deadline = juce::Time::getMillisecondCounterHiRes() + 30000.0;
    while (!done && juce::Time::getMillisecondCounterHiRes() < deadline)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    CHECK(done);
    CHECK(ok);
    CHECK(controller.getVocoder() != nullptr);
    CHECK(!controller.getVocoder()->isLoaded());
    CHECK(controller.getVocoder()->getLoadState() ==
          Vocoder::LoadState::NotLoaded);

    std::cout << "PsolaWithoutModelTests passed\n";
    return 0;
}
