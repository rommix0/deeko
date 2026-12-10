// MIDI in: General MIDI drum notes to the twelve voices (spec 2026-12-09-app, "MIDI in"; user's OK 2026-12-09).
#pragma once
#include "Triggers.h"

namespace deeko {

// The voice a note plays, or -1 for none.
inline int voiceForNote(int note)
{
    switch (note) {
    case 36: return BassDrum;
    case 38: return Snare;
    case 40: return RollingDrum;
    case 42: return Charleston;
    case 49: return Cymbal1;
    case 51: return Cymbal2;
    case 60: return Block1;
    case 61: return Timbale2;
    case 64: return Timbal1;
    case 75: return Clave;
    case 76: return Block2;
    case 81: return Triangle;
    default: return -1;
    }
}

} // namespace deeko
