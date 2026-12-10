// MIDI in: the twelve voices on one octave, 36-47 (C3-B3 in FL Studio), each on the nearest General MIDI slot: kick,
// snare and closed hi-hat on their GM notes, the timbales and BLOCK 1 on the toms rising in pitch (the user's call at
// the try-out, 2026-12-10, in place of the spread-out GM map of spec 2026-12-09-app).
#pragma once
#include "Triggers.h"

namespace deeko {

// The voice a note plays, or -1 for none.
inline int voiceForNote(int note)
{
    switch (note) {
    case 36: return BassDrum;    // GM bass drum
    case 37: return Clave;       // side stick
    case 38: return Snare;       // snare
    case 39: return Block2;      // hand clap
    case 40: return RollingDrum; // electric snare
    case 41: return Timbal1;     // low floor tom
    case 42: return Charleston;  // closed hi-hat
    case 43: return Timbale2;    // high floor tom
    case 44: return Triangle;    // pedal hi-hat
    case 45: return Block1;      // low tom
    case 46: return Cymbal2;     // open hi-hat
    case 47: return Cymbal1;     // low-mid tom
    default: return -1;
    }
}

} // namespace deeko
