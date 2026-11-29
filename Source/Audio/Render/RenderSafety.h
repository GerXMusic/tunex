// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#pragma once

#include "../../JuceHeader.h"
#include "../../Models/Project.h"
#include "../../Models/RenderPlan.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

/**
 * V2 / D-395: la seguridad del render vive en el borde, no en el DSP.
 *
 * Este modulo no sintetiza nada y no cambia ni una muestra: decide si un pase
 * puede empezar (precondiciones del bloque), si lo que el pase escribio se
 * puede publicar (postcondiciones) y que audio anterior se conserva como
 * ultimo bueno. Los errores son tipados para que el borde —el recorrido de
 * bloques de `EditorController`— pueda reaccionar sin adivinar por un `bool`.
 *
 * Nada de lo que hay aqui conoce la UI ni el plug-in: solo `Project`,
 * `renderPlan` y el buffer.
 */
namespace renderSafety {

enum class RenderError
{
    None = 0,
    // El bloque del plan ya no describe el proyecto vivo: una nota cambio de
    // geometria, de revision o el numero de notas cambio. Se descarta entero.
    StalePlan,
    // El bloque no es un rango renderizable (vacio, invertido, fuera de la
    // rejilla de analisis). Es un fallo de construccion del plan, no del DSP.
    InvalidRange,
    // Falta la fuente analizada (mel, f0 o la onda de trabajo).
    SourceNotReady,
    // El pase lo cancelo una peticion mas nueva; no es un fallo.
    Cancelled,
    // El DSP devolvio audio que no se puede publicar (no finito o con un salto
    // de costura imposible).
    DspFailure
};

const char *describe(RenderError error);

// Un reintento tiene sentido cuando el mismo trabajo puede salir bien a la
// segunda (DSP). Un plan viejo no se arregla repitiendolo: pide un plan nuevo.
bool isRetryable(RenderError error);

/** `Result<T, RenderError>` del borde: o el valor, o el error tipado. */
template <typename T>
class Result
{
public:
    static Result success(T value) { return Result(std::move(value), RenderError::None); }
    static Result failure(RenderError error) { return Result(std::nullopt, error); }

    bool ok() const { return error_ == RenderError::None; }
    RenderError error() const { return error_; }
    const T *operator->() const { return value_ ? &*value_ : nullptr; }
    const T &value() const { return *value_; }
    T &value() { return *value_; }
    const T &valueOr(const T &fallback) const { return value_ ? *value_ : fallback; }

private:
    Result(std::optional<T> value, RenderError error)
        : value_(std::move(value)), error_(error) {}

    std::optional<T> value_;
    RenderError error_ = RenderError::None;
};

/**
 * Identidad estructural de la fuente analizada (`sourceEpoch`).
 *
 * No existia en 0.1.7. Se deriva de datos que cambian si el host o el editor
 * sustituyen el audio o el analisis: forma del buffer, rejilla de analisis y
 * ocho sondas del audio pristino. Es barata (una vez por cadena) y determinista.
 */
struct SourceIdentity
{
    std::uint64_t epoch = 0;
    int frameCount = 0;
    int sampleCount = 0;
    int sampleRate = 0;
    int channels = 0;
    // V5 (D-405): la generacion del analisis entra en el epoch. Las sondas no
    // distinguen un reanalisis de la misma onda; esto si.
    std::uint64_t analysisGeneration = 0;
    // Las sondas se tomaron de `originalWaveform` (estable). Si la fuente era
    // la onda de trabajo, el propio render la reescribe y su hash no puede
    // compararse entre el principio y el final de un pase.
    bool probesFromOriginal = false;
    bool ready = false;
};

SourceIdentity inspectSource(const Project &project);

/**
 * V5 (D-405): la fuente con la que un pase empezo sigue siendo la viva.
 *
 * Se compara siempre lo estructural (marcos, muestras, tasa, canales,
 * generacion del analisis) y el epoch solo cuando sus sondas salieron de la
 * onda pristina. Es la comprobacion que `gateBlock` no puede hacer: alli solo
 * llega una identidad ya tomada.
 */
bool sourceMatchesForPublish(const SourceIdentity &expected,
                             const SourceIdentity &live);

/**
 * Revision estrutural del proyecto para el job: la mayor `dirtyRevision` de
 * nota y la del rango F0. Es la que un plan lleva encima (`renderPlan::Plan`
 * guarda la de cada nota); no sustituye a `MainComponent::dirtyRevision`, que
 * es de la UI y no llega hasta aqui.
 */
std::uint64_t structuralRevision(const Project &project);

/** Lo que el borde entrega al pase cuando el bloque pasa la puerta. */
struct GatedBlock
{
    renderPlan::Block block;
    std::uint64_t revision = 0;
    SourceIdentity source;
    // Bloques del plan que solapan con este por el padding D-248. Si el bloque
    // se descarta, el vecino solapado se re-renderiza entero (su audio se
    // escribio con una geometria que ya no es la viva).
    int previousBlock = -1;
    int nextBlock = -1;
};

/**
 * Precondiciones de un bloque del plan contra el proyecto VIVO.
 *
 * Orden de comprobacion: fuente, rango, y solo despues frescura. Se compara por
 * nota indexada: misma `dirtyRevision` y misma geometria (start/end). No se
 * compara nada mas: una nota que solo cambio `renderedEdit` sigue siendo el
 * mismo trabajo.
 */
Result<GatedBlock> gateBlock(const renderPlan::Plan &plan, int blockIndex,
                             const Project &project,
                             const SourceIdentity &source);

/**
 * Staging: copia del tramo antes del pase y vuelta atras si lo escrito no se
 * puede publicar. Restaurar es copiar las muestras tal cual (bit a bit), no
 * mezclar: es la publicacion atomica del bloque (todo o nada).
 *
 * El tramo se recuerda siempre (es lo que se valida). La copia va a RAM si
 * cabe en `kMaxCopySamples` y, si no, se vierte a un fichero temporal
 * (`kMaxSpillBytes` como tope): V5 (D-405) encontro que un tramo grande se
 * quedaba sin copia y un NaN del DSP no se podia retirar del audio publicado.
 * Un tramo que excede tambien el tope de vertido se valida igual, sin vuelta
 * atras, y se registra como tal (`hasCopy() == false`).
 *
 * Todo esto corre en el hilo de mensajes (el borde de la cadena); no es
 * camino RT y el vertido es E/S de fichero legitima aqui.
 */
class BlockStaging
{
public:
    static constexpr int kMaxCopySamples = 4000000; // 4 M muestras por canal
    // 512 MB de fichero temporal: por encima no hay vuelta atras (se valida).
    static constexpr unsigned long long kMaxSpillBytes = 512ull * 1024ull * 1024ull;

    void capture(const juce::AudioBuffer<float> &buffer, int firstSample, int lastSample);
    bool valid() const { return lastSample_ > firstSample_; }
    // Hay copia para volver atras (en RAM o vertida a disco).
    bool hasCopy() const { return hasCopy_; }
    int firstSample() const { return firstSample_; }
    int lastSample() const { return lastSample_; }
    int numSamples() const { return lastSample_ - firstSample_; }
    // V5: la copia vive en un fichero temporal (tramo mayor que la RAM).
    bool spilled() const { return spilled_; }
    // Bytes que ocupa la copia vertida (0 si esta en RAM).
    unsigned long long spilledBytes() const { return spilledBytes_; }
    // Canales guardados en la copia vertida (0 si esta en RAM).
    int spilledChannels() const { return spilledChannels_; }
    // Vuelve a dejar el buffer como estaba antes del pase (si hay copia).
    void restore(juce::AudioBuffer<float> &buffer) const;
    void clear();

private:
    juce::AudioBuffer<float> prior_;
    std::unique_ptr<juce::TemporaryFile> spill_;
    unsigned long long spilledBytes_ = 0;
    int spilledChannels_ = 0;
    bool spilled_ = false;
    bool hasCopy_ = false;
    int firstSample_ = 0;
    int lastSample_ = 0;
};

/**
 * Postcondiciones de lo que un pase escribio en un bloque.
 *
 * Finitos y longitud son duros. La continuidad se mide solo en las dos
 * costuras (una muestra a cada lado): un salto mayor que 1,0 entre muestras
 * vecinas es una discontinuidad de escala completa, no material.
 */
struct AudioCheck
{
    RenderError error = RenderError::None;
    int firstBadSample = -1;
    int samples = 0;
    float leftSeamStep = 0.0f;
    float rightSeamStep = 0.0f;
};

inline constexpr float kMaxSeamStep = 1.0f;

AudioCheck checkCommittedAudio(const juce::AudioBuffer<float> &buffer,
                               int firstSample, int lastSample, int hopSize,
                               int startFrame, int endFrame);

/**
 * Ultimo audio bueno por bloque de motor (D-395), solo metadatos desde V6.
 *
 * Una entrada solo vale si no cambiaron `revision`, `geometry` (start/end) ni
 * `sourceEpoch`. Al invalidarse se BORRA: no hay audio viejo al que volver y el
 * bloque se re-renderiza entero.
 *
 * V6 (D-406): la entrada guarda el sello, no las muestras. `samples()` no
 * tenia ningun consumidor de produccion (solo dos tests) y cada publicacion
 * retenia una copia del tramo completo: medido, +32 MB por un bloque de 4 M
 * muestras estereo y +8 MB por uno de 1 M. El audio que suena es el compuesto
 * y la vuelta atras real la hace `BlockStaging`; esta copia era una segunda
 * verdad que nadie leia.
 */
class LastGoodRegistry
{
public:
    struct Stamp
    {
        std::uint64_t revision = 0;
        std::uint64_t sourceEpoch = 0;
        int startFrame = -1;
        int endFrame = -1;
    };

    // V6 (D-406): sin muestras. El sello es lo unico que decide validez.
    void publish(const Stamp &stamp);
    // True solo si hay entrada y su sello es identico al vivo.
    bool isValid(const Stamp &live) const;
    bool invalidateIfChanged(const Stamp &live);
    void invalidate(int startFrame, int endFrame);
    void clear();
    int size() const { return static_cast<int>(entries_.size()); }

private:
    struct Entry
    {
        Stamp stamp;
    };

    static bool sameBlock(const Stamp &a, const Stamp &b)
    {
        return a.startFrame == b.startFrame && a.endFrame == b.endFrame;
    }

    std::vector<Entry> entries_;
};

} // namespace renderSafety
