#pragma once

#include "../JuceHeader.h"
#include "AudioEngine.h"
#include "EditorNotice.h"
#include "Engine/PlaybackController.h"
#include "FCPEPitchDetector.h"
#include "PitchDetectorType.h"
#include "RMVPEPitchDetector.h"
#include "GAMEDetector.h"
#include "Synthesis/IncrementalSynthesizer.h"
#include "Render/RenderEdge.h"
#include "../Models/SynthesisEngineType.h"
#include "Vocoder.h"
#include "../Models/Project.h"
#include "../Utils/Core/AppLogger.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <cstdint>
#include <memory>
#include <thread>

class EditorController
{
public:
  explicit EditorController(bool enableAudioDevice);
  ~EditorController();

  // Signal cancellation without waiting; safe to repeat before destruction.
  void requestShutdown();

  Project *getProject() const { return project.get(); }
  // V2 (D-402): entregar o cambiar el Project invalida cualquier cadena de
  // render en vuelo: sube la epoca y espera al apply antes de soltar el viejo.
  std::unique_ptr<Project> takeProject();
  void setProject(std::unique_ptr<Project> newProject);
  // V2: el dueno va a REESCRIBIR el Project en sitio (mismo puntero). Corta y
  // drena lo que este leyendo el apply antes de tocar los buffers.
  void invalidatePendingRenders();
  std::uint64_t bumpRenderChainEpoch() {
    return renderChainEpoch.fetch_add(1) + 1;
  }

  AudioEngine *getAudioEngine() const { return audioEngine.get(); }
  Vocoder *getVocoder() const { return vocoder.get(); }
  IncrementalSynthesizer *getIncrementalSynth() const
  {
    return incrementalSynth.get();
  }
  PlaybackController *getPlaybackController() const
  {
    return playbackController.get();
  }

  void setPitchDetectorType(PitchDetectorType type)
  {
    pitchDetectorType = type;
  }

  // The rendering engine. A controller either owns its setting (the
  // standalone app) or shares one with every other controller of its plug-in
  // instance (SynthesisEnginePreference). All reads and writes go through
  // these two, so a shared value cannot be bypassed by a stale copy.
  void setSynthesisEngineType(SynthesisEngineType type);
  SynthesisEngineType getSynthesisEngineType() const;

  // From now on read and write the engine in @p shared instead of the own
  // member. Pass the same object to every controller of one plug-in instance.
  void shareSynthesisEngine(std::shared_ptr<SynthesisEnginePreference> shared);

  void setDeviceConfig(const juce::String &deviceName, int gpuDeviceId)
  {
    device = deviceName;
    deviceId = gpuDeviceId;
  }

  void reloadInferenceModels(bool async);
  bool isSelectedPitchDetectorLoaded() const;
  bool isInferenceBusy() const;
  bool isLoading() const { return isLoadingAudio.load(); }

  using ProgressCallback =
      std::function<void(double, const juce::String &)>;
  using LoadCompleteCallback =
      std::function<void(const juce::AudioBuffer<float> &)>;
  using CancelCallback = std::function<void()>;

  void loadAudioFileAsync(const juce::File &file,
                          const ProgressCallback &onProgress,
                          const LoadCompleteCallback &onComplete,
                          const CancelCallback &onCancelled);
  void setHostAudioAsync(const juce::AudioBuffer<float> &buffer,
                         double sampleRate,
                         const ProgressCallback &onProgress,
                         const LoadCompleteCallback &onComplete);
  void requestCancelLoading();

  void resynthesizeIncrementalAsync(
      Project &project,
      const std::function<void(const juce::String &)> &onProgress,
      const std::function<void(bool)> &onComplete,
      std::atomic<bool> &pendingRerun,
      bool isPluginMode);

  // V2 (D-402): el dueno del flag lo presta compartido. Es la forma que usa el
  // plugin para un render por modificacion: el flag vive en el handle de la
  // modificacion y la cadena lo retiene, de modo que retirar la entrada del
  // mapa no deja una referencia colgada.
  void resynthesizeIncrementalAsync(
      Project &project,
      const std::function<void(const juce::String &)> &onProgress,
      const std::function<void(bool)> &onComplete,
      std::shared_ptr<std::atomic<bool>> pendingRerun,
      bool isPluginMode);

  void analyzeAudio(Project &targetProject,
                    const std::function<void(double, const juce::String &)>
                        &onProgress,
                    std::function<void()> onComplete = nullptr);

  void segmentIntoNotes(Project &targetProject,
                        std::function<void()> onStreamingUpdate = nullptr,
                        std::function<void(double)> onProgress = nullptr);

  void analyzeAudioAsync(
      const std::function<void(Project &)> &onProjectReady,
      const std::function<void()> &onProjectChanged);

  void segmentIntoNotesAsync(
      const std::function<void(Project &)> &onProjectReady,
      const std::function<void()> &onNotesChanged);

  // V6 (D-406) / V8 (D-408): un problema del analisis -modelos GAME, modelo
  // ausente o ilegible, inferencia vacia, vocoder o runtime ONNX- viaja como
  // estado del editor, nunca como dialogo. Los caminos de analisis lo publican
  // (tambien desde su hilo de fondo) y el timer del editor lo recoge para
  // pintarlo en el rail. El detalle va al log y al tooltip; nada abre ventana.
  //
  // `publishEditorNotice` es publico a proposito: es el unico canal de
  // presentacion del editor y asi el consumidor (timer/rail) se puede probar sin
  // cargar modelos.
  bool takeEditorNotice(EditorNotice &out);
  void publishEditorNotice(EditorNotice notice);

private:
  void publishEditorNotice(EditorNotice::Kind kind, juce::String summary,
                           juce::String detail);
  // D-292: one pass of a chain over an immutable plan. `plan` is built once at
  // the start of the chain and never rebuilt while it runs; `blockIndex` is the
  // controller's local walk (nothing is stored in the Project).
  void runIncrementalPass(
      Project &project,
      const std::function<void(const juce::String &)> &onProgress,
      const std::function<void(bool)> &onComplete,
      std::shared_ptr<std::atomic<bool>> pendingRerun, bool isPluginMode,
      std::shared_ptr<const renderPlan::Plan> plan, int blockIndex,
      std::uint64_t chainEpoch);

  // V2/D-395: el borde del render. Vive aqui porque este es el unico sitio que
  // llama a `synthesizeRegion` en produccion (VST3 y standalone). Se toca solo
  // desde el hilo de mensajes; el audio lo escribe el hilo de aplicacion del
  // sintetizador y se valida despues, en el cierre del pase.
  renderSafety::RenderEdge renderEdge;
  GPUProvider getProviderFromDevice(const juce::String &device) const;
  std::unique_ptr<Project> project;
  std::unique_ptr<AudioEngine> audioEngine;
  std::unique_ptr<FCPEPitchDetector> fcpePitchDetector;
  std::unique_ptr<RMVPEPitchDetector> rmvpePitchDetector;
  std::unique_ptr<GAMEDetector> gameDetector;
  std::unique_ptr<Vocoder> vocoder;
  std::unique_ptr<IncrementalSynthesizer> incrementalSynth;
  std::unique_ptr<PlaybackController> playbackController;

  juce::File fcpeModelPath;
  juce::File melFilterbankPath;
  juce::File centTablePath;
  juce::File rmvpeModelPath;
  juce::File gameModelDir;
  // V6 (D-406) / V8 (D-408): last analysis notice for the editor timer (see
  // takeEditorNotice). Guarded by its own lock because analysis can run on a
  // background thread.
  juce::CriticalSection noticeLock;
  EditorNotice pendingNotice;
  PitchDetectorType pitchDetectorType = PitchDetectorType::FCPE;
  // Own setting, read only while sharedSynthesisEngine is null.
  SynthesisEngineType synthesisEngineType = defaultSynthesisEngineType();
  std::shared_ptr<SynthesisEnginePreference> sharedSynthesisEngine;
  juce::String device = "CPU";
  int deviceId = 0;

  std::atomic<bool> shuttingDown{false};
  // V2 (D-402): generacion de la cadena de render. Cambiar o entregar el
  // Project la sube; cada pase y cada cierre comprueba que sigue siendo la
  // suya antes de tocar `project`.
  std::atomic<std::uint64_t> renderChainEpoch{0};
  std::atomic<bool> isReloadingModels{false};
  std::thread modelReloadThread;

  // Async load state
  std::thread loaderThread;
  std::thread loaderJoinerThread;
  std::atomic<bool> isLoadingAudio{false};
  std::atomic<bool> cancelLoadingFlag{false};
  std::atomic<std::uint64_t> hostAnalysisJobId{0};

  // Async render state

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EditorController)
};
