#pragma once

#include "../JuceHeader.h"
#if __APPLE__
#include "CoreMLVocoderBackend.h"
#endif
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#ifdef HAVE_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>
#ifdef USE_DIRECTML
#include <dml_provider_factory.h>
#endif
#endif

/**
 * PC-NSF-HiFiGAN Vocoder wrapper using Core ML on macOS and ONNX Runtime elsewhere.
 * Converts mel spectrogram + F0 to waveform with pitch control.
 */
class Vocoder
{
public:
  Vocoder();
  ~Vocoder();

  // Stop accepting work and let active inference exit at its next chunk.
  void requestShutdown();

  /**
   * Load vocoder model from ONNX file.
   * @param modelPath Path to .onnx model file
   * @return true if successful
   */
  bool loadModel(const juce::File &modelPath);

  /**
   * Check if model is loaded.
   */
  bool isLoaded() const { return loaded; }

  // D-197: load + one warm-up inference on a worker thread so the caller
  // (message thread when the engine selector changes) never blocks.
  enum class LoadState { NotLoaded, Loading, Ready, Failed };
  LoadState getLoadState() const { return loadState.load(); }
  bool isReady() const { return getLoadState() == LoadState::Ready; }
  bool beginAsyncLoad(const juce::File &modelPath);
  bool warmUp();

  /**
   * Check if ONNX Runtime is available.
   */
  static bool isOnnxRuntimeAvailable();

  /**
   * Synthesize waveform from mel spectrogram and F0.
   * @param mel Mel spectrogram [T, NUM_MELS] (T frames, each with NUM_MELS
   * values)
   * @param f0 F0 values [T] (fundamental frequency per frame)
   * @param cancelFlag D-285: si se pone a true, se abandona entre trozos de
   * 1024 frames. El resultado es el mismo que sin cancelar; solo cambia cuando
   * se deja de esperar.
   * @return Synthesized waveform, or empty vector on failure/cancellation
   */
  std::vector<float> infer(const std::vector<std::vector<float>> &mel,
                           const std::vector<float> &f0,
                           const std::atomic<bool> *cancelFlag = nullptr);

  /**
   * Synthesize with pitch shift.
   * @param mel Mel spectrogram
   * @param f0 F0 values
   * @param pitchShiftSemitones Pitch shift in semitones (+12 = one octave up)
   * @return Synthesized waveform
   */
  std::vector<float>
  inferWithPitchShift(const std::vector<std::vector<float>> &mel,
                      const std::vector<float> &f0, float pitchShiftSemitones);

  /**
   * Asynchronous inference with callback.
   * @param mel Mel spectrogram
   * @param f0 F0 values
   * @param callback Called with result on completion
   */
  void inferAsync(std::vector<std::vector<float>> mel,
                  std::vector<float> f0,
                  std::function<void(std::vector<float>)> callback,
                  std::shared_ptr<std::atomic<bool>> cancelFlag = nullptr);

  // Model parameters
  int getSampleRate() const { return sampleRate; }
  int getHopSize() const { return hopSize; }
  int getNumMels() const { return numMels; }
  bool isPitchControllable() const { return pitchControllable; }

  // 0.5.18 V2: hook de TEST del troceado (kMaxChunkFrames/kOverlapFrames).
  // No existe fuera de PITCHNET_BUILD_TESTS; con 0,0 vuelve al default
  // 1024/16. El producto no lo llama.
#if PITCHNET_BUILD_TESTS
  static void setTestChunking(size_t maxFrames, size_t overlapFrames);
  static size_t getTestMaxChunkFrames();
  static size_t getTestOverlapFrames();

  // 0.5.18 V3: hook de TEST de las session options. 0 = default del producto;
  // spinning -1 = default, 0 = off, 1 = on. Solo afecta a la proxima sesion
  // que se cree (loadModel/reloadModel).
  static void setTestSessionOptions(int intraThreads, int interThreads,
                                    int allowSpinning);

  // 0.6 V5 (estudio): fuerza la arena de CPU de la proxima sesion. Solo
  // existe con PITCHNET_BUILD_TESTS; el producto no lo llama.
  static void setTestCpuArena(bool enabled);
  static int getTestCpuArena();

  // 0.6 V2 (estudio): una sola Run con batch=N. mel [N,128,maxFrames] y
  // f0 [N,maxFrames] rellenados con 0 hasta el maximo; cada salida se recorta
  // a frameCounts[n]*hop. Solo existe con PITCHNET_BUILD_TESTS y nunca se
  // llama desde el render de producto.
  std::vector<std::vector<float>> inferBatchForTesting(
      const std::vector<std::vector<std::vector<float>>> &melBlocks,
      const std::vector<std::vector<float>> &f0Blocks,
      const std::vector<size_t> &frameCounts, double *packMsOut = nullptr,
      double *runMsOut = nullptr);
#endif

  // D-509: identidad para la cache de bloques (modelo y dispositivo efectivo).
  juce::File getModelFile() const { return modelFile; }
  juce::String getEffectiveExecutionDevice() const
  {
    return effectiveExecutionDevice();
  }
  int getEffectiveExecutionDeviceId() const
  {
    return effectiveExecutionDeviceId();
  }

  // Device settings
  void setExecutionDevice(const juce::String &device);
  /// Device the next session will use: the shared preference if one has been
  /// set, otherwise this instance's default.
  juce::String getExecutionDevice() const;
  void setExecutionDeviceId(int deviceId);
  int getExecutionDeviceId() const;

  /// Rebuild the session when the shared device preference changed since this
  /// session was created. No-op when nothing changed. Safe before every render.
  void applySharedDevicePreference();

  // Reload model with new settings (call after changing device)
  bool reloadModel();

private:
  struct AsyncTask
  {
    std::vector<std::vector<float>> mel;
    std::vector<float> f0;
    std::function<void(std::vector<float>)> callback;
    std::shared_ptr<std::atomic<bool>> cancelFlag;
  };

  bool loaded = false;
  int sampleRate = 44100;
  int hopSize = 512;
  int numMels = 128;
  bool pitchControllable = true;

#ifdef USE_DIRECTML
  juce::String executionDevice = "DirectML";
#elif defined(USE_CUDA)
  juce::String executionDevice = "CUDA";
#else
  juce::String executionDevice = "CPU";
#endif

  juce::File modelFile;
  std::thread loadThread;
  std::atomic<LoadState> loadState{LoadState::NotLoaded};
#if __APPLE__
  juce::File coreMLModelFile;
  std::unique_ptr<CoreMLVocoderBackend> coreMLBackend;
  bool usingCoreMLModel = false;
#endif
  std::unique_ptr<std::ofstream> logFile;
  int executionDeviceId = 0;

  /// Preference generation the current session was built with. When the shared
  /// preference moves past it, the session is rebuilt before the next render.
  std::atomic<std::uint64_t> sessionDeviceGeneration{0};

  /// Device actually used when building a session (shared preference wins).
  juce::String effectiveExecutionDevice() const;
  int effectiveExecutionDeviceId() const;

  // Thread safety for async operations
  std::atomic<bool> isShuttingDown{false};
  std::atomic<int> activeAsyncTasks{0};
  std::mutex asyncMutex;
  std::condition_variable asyncCondition;
  std::thread asyncWorker;
  std::deque<AsyncTask> asyncQueue;

  // Mutex to protect ONNX session access during inference
  mutable std::mutex inferenceMutex;

  void log(const std::string &message);

#ifdef HAVE_ONNXRUNTIME
  std::unique_ptr<Ort::Env> onnxEnv;
  std::unique_ptr<Ort::Session> onnxSession;
  std::unique_ptr<Ort::IoBinding> ioBinding;
  std::unique_ptr<Ort::AllocatorWithDefaultOptions> allocator;

  // Input/output names (cached)
  std::vector<const char *> inputNames;
  std::vector<const char *> outputNames;
  std::vector<std::string> inputNameStrings;
  std::vector<std::string> outputNameStrings;

  // Reused per-inference buffers to avoid frequent heap allocations.
  std::vector<float> melScratch;
  std::vector<float> f0Scratch;
  std::vector<int64_t> melShapeScratch;
  std::vector<int64_t> f0ShapeScratch;
  std::vector<Ort::Value> inputTensorScratch;
  std::vector<Ort::Value> outputTensorScratch;

  // Single-chunk ONNX inference (caller must hold inferenceMutex).
  // Returns empty vector on failure.
  std::vector<float> inferChunkLocked(const std::vector<std::vector<float>> &mel,
                                      const std::vector<float> &f0,
                                      size_t numFrames);

  // Create session options based on current settings
  Ort::SessionOptions createSessionOptions();
#endif

#if __APPLE__
  std::vector<float>
  inferCoreMLChunkLocked(const std::vector<std::vector<float>> &mel,
                         const std::vector<float> &f0,
                         size_t numFrames);
#endif

  juce::File resolvePreferredModelFile(const juce::File &requestedModelPath) const;
};
