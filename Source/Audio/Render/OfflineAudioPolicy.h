// TuneX - Copyright (C) 2026 Keinoaza
// Part of TuneX, a modified version of PitchNet. Licensed under the GNU
// Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.

#pragma once

#include <cstdint>

// 0.5.9 (D-497): audio que puede servirse en un render offline.
//
// En tiempo real se sirve siempre lo publicado (el usuario sigue oyendo el
// audio anterior mientras llega el render). En offline, un render del host no
// puede llevar audio anterior a la última edición: el export saldría con la
// versión vieja. Si el audio no es el del modelo vivo, la región calla (falla
// visible) en vez de mentir. Revisión 0 = archivo/estado anterior a las
// revisiones: se mantiene el comportamiento previo.
inline bool offlineMayServeAudio(bool realtime, std::uint64_t liveModelRevision,
                                 std::uint64_t publishedModelRevision)
{
    if (realtime)
        return true;
    if (liveModelRevision == 0 || publishedModelRevision == 0)
        return true; // legado o todavía sin publicar: comportamiento previo
    return liveModelRevision == publishedModelRevision;
}
