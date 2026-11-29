// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
// La cadena de render y su borde, extraida de EditorController.cpp sin cambiar
// ninguna decision. V2/D-395: la puerta del bloque vive en RenderEdge; aqui
// solo se recorre el plan y se decide que pase sigue.
//
// V2 (D-402): la cadena ya no retiene el Project por confianza. Cada cierre y
// cada reanudacion comprueba la epoca de la cadena: cambiar o entregar el
// Project la sube, y un callback de una cadena vieja termina sin tocar nada.
// El flag de re-lanzamiento viaja como shared_ptr para que retirar la entrada
// de un render por modificacion no deje una referencia colgada.

#include "../EditorController.h"
#include "../../Utils/Core/Constants.h"
#include "../../Utils/Core/Localization.h"
#include "../../Utils/Core/PlatformPaths.h"

void EditorController::resynthesizeIncrementalAsync(
    Project &project,
    const std::function<void(const juce::String &)> &onProgress,
    const std::function<void(bool)> &onComplete,
    std::atomic<bool> &pendingRerun,
    bool isPluginMode)
{
  // Compatibilidad: el dueno conserva el flag. La cadena solo lo retiene
  // mientras el llamador sigue vivo, que es el contrato de siempre para las
  // rutas del editor y de los tests.
  resynthesizeIncrementalAsync(
      project, onProgress, onComplete,
      std::shared_ptr<std::atomic<bool>>(std::shared_ptr<void>(), &pendingRerun),
      isPluginMode);
}

void EditorController::resynthesizeIncrementalAsync(
    Project &project,
    const std::function<void(const juce::String &)> &onProgress,
    const std::function<void(bool)> &onComplete,
    std::shared_ptr<std::atomic<bool>> pendingRerun,
    bool isPluginMode)
{
  auto *synth = incrementalSynth.get();
  if (!synth || !vocoder || !pendingRerun)
  {
    if (onComplete)
      onComplete(false);
    return;
  }

  if (synth->isSynthesizing())
  {
    pendingRerun->store(true);
    synth->cancel();
    return;
  }

  auto &audioData = project.getAudioData();
  if (audioData.melSpectrogram.empty() || audioData.f0.empty())
  {
    if (onComplete)
      onComplete(false);
    return;
  }

  // D-285: "no hay nada que renderizar" no es un fallo. Antes este caso
  // entregaba `false`, envenenaba la cadena de cierre (finishBackendRender con
  // fallo) y mostraba «Render fallo» sin que nada hubiera fallado. Va antes de
  // la carga del vocoder: un proyecto limpio no tiene por que cargarlo.
  if (!project.hasDirtyNotes() && !project.hasF0DirtyRange())
  {
    if (onComplete)
      onComplete(true);
    return;
  }

  // D-292: el plan de la cadena se construye AQUI, desde el estado sucio actual,
  // y es inmutable mientras la cadena vive. Ni el Project ni un cursor guardado
  // deciden el bloque siguiente: lo decide esta copia.
  auto plan = std::make_shared<renderPlan::Plan>(
      renderPlan::build(project, getSynthesisEngineType()));
  if (plan->empty())
  {
    if (onComplete)
      onComplete(true);
    return;
  }
  // V2/D-395: identidad de la fuente y job de esta cadena. `request` solo
  // registra y aplica coalescing/latest-plan-wins; no arranca nada por su
  // cuenta ni cambia el orden de D-261.
  renderEdge.beginChain(project, static_cast<int>(plan->blocks.size()));

  LOG("D-292: plan de render rev=" + juce::String(plan->revision) +
      " bloques=" + juce::String(static_cast<int>(plan->blocks.size())) +
      " f0=[" + juce::String(plan->f0StartFrame) + "," +
      juce::String(plan->f0EndFrame) + ")");
  runIncrementalPass(project, onProgress, onComplete, std::move(pendingRerun),
                     isPluginMode, std::move(plan), 0,
                     renderChainEpoch.load());
}

void EditorController::runIncrementalPass(
    Project &project,
    const std::function<void(const juce::String &)> &onProgress,
    const std::function<void(bool)> &onComplete,
    std::shared_ptr<std::atomic<bool>> pendingRerun, bool isPluginMode,
    std::shared_ptr<const renderPlan::Plan> plan, int blockIndex,
    std::uint64_t chainEpoch)
{
  // V2 (D-402): una cadena de un Project que ya no existe no toca nada.
  if (chainEpoch != renderChainEpoch.load())
  {
    if (onComplete)
      onComplete(false);
    return;
  }

  auto *synth = incrementalSynth.get();
  if (!synth || !vocoder || !pendingRerun)
  {
    if (onComplete)
      onComplete(false);
    return;
  }

  auto &audioData = project.getAudioData();
  if (audioData.melSpectrogram.empty() || audioData.f0.empty())
  {
    if (onComplete)
      onComplete(false);
    return;
  }

  const bool hasBlock = plan && blockIndex >= 0 &&
                        blockIndex < static_cast<int>(plan->blocks.size());
  if (!hasBlock && !project.hasDirtyNotes() && !project.hasF0DirtyRange())
  {
    if (onComplete)
      onComplete(true);
    return;
  }

  if (!vocoder->isReady())
  {
    auto modelPath = PlatformPaths::getVocoderModelFile();
    if (!modelPath.exists())
    {
      if (onComplete)
        onComplete(false);
      return;
    }
    // D-197: never load the model (or pay the first Ort::Run) on the calling
    // thread. Poll the worker from the message thread and continue once ready.
    if (vocoder->getLoadState() == Vocoder::LoadState::NotLoaded)
    {
      if (onProgress)
        onProgress(TR("progress.loading_vocoder"));
      vocoder->beginAsyncLoad(modelPath);
    }
    if (vocoder->getLoadState() == Vocoder::LoadState::Failed)
    {
      if (onComplete)
        onComplete(false);
      return;
    }
    if (vocoder->getLoadState() == Vocoder::LoadState::Loading)
    {
      juce::Timer::callAfterDelay(
          50, [this, projectPtr = &project, onProgress, onComplete,
               pending = pendingRerun, isPluginMode, plan, blockIndex,
               chainEpoch]() {
            if (chainEpoch != renderChainEpoch.load())
            {
              if (onComplete)
                onComplete(false);
              return;
            }
            runIncrementalPass(*projectPtr, onProgress, onComplete, pending,
                               isPluginMode, plan, blockIndex, chainEpoch);
          });
      return;
    }
  }

  // D-292: el bloque del plan manda. El override D-291 se limpia siempre: el
  // camino de producción no lo usa y no puede quedar uno de una cadena previa.
  //
  // V2/D-395: la puerta del bloque. Con plan, el pase solo empieza si el bloque
  // sigue describiendo el proyecto vivo. Un bloque viejo se descarta ENTERO —no
  // se renderiza ni se commitea a medias—, se marca junto con su vecino
  // solapado por el padding D-248, y el cierre pide un plan nuevo. Sin plan
  // (curva F0 o red D-291) no hay bloque que juzgar y se comporta como antes.
  if (hasBlock)
  {
    const auto decision = renderEdge.beginBlock(*plan, blockIndex, project);
    if (!decision.run)
    {
      const auto &block = plan->blocks[static_cast<size_t>(blockIndex)];
      LOG("V2: bloque " + juce::String(blockIndex) + " [" +
          juce::String(block.startFrame) + "," + juce::String(block.endFrame) +
          ") descartado: " + renderSafety::describe(decision.error));
      if (decision.error == renderSafety::RenderError::StalePlan)
      {
        // Los otros bloques del plan son trabajo independiente: la cadena sigue
        // su recorrido y su cierre reconstruye el plan con el estado vivo.
        if (blockIndex + 1 < static_cast<int>(plan->blocks.size()))
        {
          runIncrementalPass(project, nullptr, onComplete, pendingRerun,
                             isPluginMode, plan, blockIndex + 1, chainEpoch);
          return;
        }
        renderEdge.endChain(true);
        if (onComplete)
          onComplete(true);
        return;
      }
      renderEdge.endChain(false);
      if (onComplete)
        onComplete(false);
      return;
    }
  }

  if (hasBlock)
    synth->setRenderPlanBlock(plan->blocks[static_cast<size_t>(blockIndex)]);
  else
    synth->clearRenderPlanBlock();
  synth->clearRenderRangeOverride();

  synth->setProject(&project);
  synth->setVocoder(vocoder.get());
  // D-296: el motor global es parte de la instantánea. Este pase usa el del
  // plan aunque la preferencia compartida haya cambiado con la cadena en vuelo.
  synth->setSynthesisEngine(plan ? plan->globalEngine : getSynthesisEngineType());
  pendingRerun->store(false);

  if (onProgress)
    onProgress(TR("progress.synthesizing"));

  AudioEngine *audioEnginePtr = nullptr;
  if (!isPluginMode && audioEngine)
    audioEnginePtr = audioEngine.get();

  synth->synthesizeRegion(
      [onProgress](const juce::String &message)
      {
        if (onProgress)
          onProgress(message);
      },
      [this, projectPtr = &project, pending = pendingRerun, onComplete,
       audioEnginePtr, isPluginMode, plan, blockIndex, hasBlock,
       chainEpoch](bool success)
      {
        // V2 (D-402): el cierre de una cadena de otro Project no puede tocar
        // `projectPtr` (pudo liberarse en setProject/takeProject).
        if (chainEpoch != renderChainEpoch.load())
        {
          if (onComplete)
            onComplete(false);
          return;
        }

        if (!success)
        {
          if (pending->exchange(false))
          {
            // Una peticion mas nueva cancelo el pase: no es un fallo.
            renderEdge.cancelChain();
            juce::MessageManager::callAsync(
                [this, projectPtr, pending, onComplete, audioEnginePtr,
                 isPluginMode, chainEpoch]()
                {
                  if (chainEpoch != renderChainEpoch.load())
                  {
                    if (onComplete)
                      onComplete(false);
                    return;
                  }
                  resynthesizeIncrementalAsync(*projectPtr, nullptr, onComplete,
                                               pending, isPluginMode);
                });
          }
          else
          {
            renderEdge.endChain(false);
            if (onComplete)
              onComplete(false);
          }
          return;
        }

        // V2/D-395: postcondicion del bloque. Lo que el DSP escribio se valida
        // antes de darlo por publicado (finitos, longitud y costura). Si no
        // pasa, el tramo vuelve a ser el ANTERIOR y el bloque y su vecino
        // quedan sucios: se re-renderizan enteros, sin parchear la costura.
        if (hasBlock && !renderEdge.publishBlock(*projectPtr, *plan, blockIndex))
        {
          renderEdge.endChain(false);
          if (onComplete)
            onComplete(false);
          return;
        }

        // D-292: un bloque del plan por pase, con el indice local de esta
        // cadena. Una edicion que llegue mientras tanto no reescribe el plan:
        // su trabajo se ve al cerrar (finishBackendRender) y arranca otra
        // cadena con un plan nuevo.
        if (hasBlock &&
            blockIndex + 1 < static_cast<int>(plan->blocks.size()))
        {
          runIncrementalPass(*projectPtr, nullptr, onComplete, pending,
                             isPluginMode, plan, blockIndex + 1, chainEpoch);
          return;
        }

        if (audioEnginePtr && !isPluginMode)
        {
          auto &audioData = projectPtr->getAudioData();
          try
          {
            audioEnginePtr->loadWaveform(audioData.waveform,
                                         audioData.sampleRate, true);
          }
          catch (...)
          {
          }
        }

        renderEdge.endChain(true);
        if (onComplete)
          onComplete(true);

        if (pending->exchange(false))
        {
          juce::MessageManager::callAsync(
              [this, projectPtr, pending, onComplete, audioEnginePtr,
               isPluginMode, chainEpoch]()
              {
                if (chainEpoch != renderChainEpoch.load())
                {
                  if (onComplete)
                    onComplete(false);
                  return;
                }
                resynthesizeIncrementalAsync(*projectPtr, nullptr, onComplete,
                                             pending, isPluginMode);
              });
        }
      });
}
