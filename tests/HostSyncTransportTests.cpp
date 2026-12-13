// D-489: el aviso de transporte pendiente no puede quedarse con el estado
// viejo. Si el host cambia otra vez antes de que el mensaje llegue al hilo de
// UI, la entrega lee el estado atomico actual y lo reentrega; el ultimo estado
// del host siempre gana.
//
// El caso rojo de base: el hilo de UI cree "parado"; llega un Play y, antes de
// que se entregue, el host hace Pause/Play/Pause. El aviso pendiente era el
// Play (copia vieja) y el Pause final se descartaba: la UI se quedaba en
// "sonando" con el host parado (medido en REAPER, D-489).
#include "../Source/Audio/Engine/HostSyncService.h"
#include "TestAssert.h"
#include <iostream>

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    HostSyncService sync;
    CHECK(!sync.isHostTransportFresh());
    CHECK(!sync.isHostPlayingAtomic());
    CHECK(sync.hostTransportAgeMs() < 0.0);
    bool deliveredPlaying = false;
    int notifications = 0;
    sync.setTransportCallback([&](const HostSyncService::TransportState& state) {
        ++notifications;
        deliveredPlaying = state.isPlaying;
    });
    const auto drain = [] {
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    };

    juce::AudioPlayHead::PositionInfo info;
    info.setIsPlaying(false);
    sync.updateFromPositionInfo(info, 48000.0);
    drain();
    CHECK(!deliveredPlaying);

    // Play queued; Pause, Play and Pause again before the message is delivered.
    // The last state is stopped, so the UI must end stopped.
    info.setIsPlaying(true);
    sync.updateFromPositionInfo(info, 48000.0);
    info.setIsPlaying(false);
    sync.updateFromPositionInfo(info, 48000.0);
    info.setIsPlaying(true);
    sync.updateFromPositionInfo(info, 48000.0);
    info.setIsPlaying(false);
    sync.updateFromPositionInfo(info, 48000.0);
    drain();
    std::cout << "D-489 convergencia parada: entregado="
              << (deliveredPlaying ? "sonando" : "parado")
              << " atomico=" << (sync.isHostPlayingAtomic() ? 1 : 0) << "\n";
    CHECK(!deliveredPlaying);
    CHECK(!sync.isHostPlayingAtomic());

    // Espejo: la UI cree "sonando"; Pause queued y Play final. Antes se
    // entregaba el Pause viejo y la UI quedaba parada con el host sonando.
    info.setIsPlaying(true);
    sync.updateFromPositionInfo(info, 48000.0);
    drain();
    CHECK(deliveredPlaying);
    info.setIsPlaying(false);
    sync.updateFromPositionInfo(info, 48000.0);
    info.setIsPlaying(true);
    sync.updateFromPositionInfo(info, 48000.0);
    info.setIsPlaying(true);
    sync.updateFromPositionInfo(info, 48000.0);
    drain();
    std::cout << "D-489 convergencia sonando: entregado="
              << (deliveredPlaying ? "sonando" : "parado")
              << " atomico=" << (sync.isHostPlayingAtomic() ? 1 : 0)
              << " avisos=" << notifications << "\n";
    CHECK(deliveredPlaying);
    CHECK(sync.isHostPlayingAtomic());

    // D-529: latido del transporte. El mismo isPlaying solo cuenta mientras el
    // hilo de audio sigue publicando bloques; REAPER deja de llamar a
    // processBlock al pausar y no manda un bloque "parado" final.
    info.setIsPlaying(true);
    sync.updateFromPositionInfo(info, 48000.0);
    const double beat = juce::Time::getMillisecondCounterHiRes();
    const bool playingAtBeat = sync.isHostPlayingAtomic(beat);
    CHECK(playingAtBeat);
    CHECK(sync.isHostTransportFresh(beat + 100.0));
    CHECK(sync.isHostPlayingAtomic(beat + 100.0));
    CHECK(!sync.isHostTransportFresh(
        beat + pitchnet::kHostTransportHeartbeatMs + 1.0));
    CHECK(!sync.isHostPlayingAtomic(
        beat + pitchnet::kHostTransportHeartbeatMs + 1.0));
    CHECK(sync.hostTransportAgeMs(beat) >= 0.0);

    // Un bloque "parado" refresca el latido pero no es reproduccion.
    info.setIsPlaying(false);
    sync.updateFromPositionInfo(info, 48000.0);
    const double stoppedBeat = juce::Time::getMillisecondCounterHiRes();
    CHECK(sync.isHostTransportFresh(stoppedBeat));
    CHECK(!sync.isHostPlayingAtomic(stoppedBeat));
    CHECK(sync.hostTransportAgeMs(stoppedBeat) >= 0.0);
    CHECK(!sync.isHostTransportFresh(
        stoppedBeat + pitchnet::kHostTransportHeartbeatMs + 1.0));

    std::cout << "D-529 latido: playing vivo=" << (playingAtBeat ? 1 : 0)
              << " tras " << pitchnet::kHostTransportHeartbeatMs << " ms="
              << (sync.isHostPlayingAtomic(
                      beat + pitchnet::kHostTransportHeartbeatMs + 1.0)
                      ? 1
                      : 0)
              << "\n";

    std::cout << "HostSyncTransportTests: en verde\n";
    return 0;
}
