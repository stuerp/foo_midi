
/** $VER: RunningNotes.h (2026.11.28) P. Stuer - Based on Valley Bell's rpc2mid (https://github.com/ValleyBell/MidiConverters). **/

#pragma once

#include "pch.h"

#include "MIDIStream.h"

#include <array>

namespace rcp
{

struct running_note_t
{
    uint8_t Channel     = 0;
    uint8_t Code        = 0;
    uint8_t Velocity    = 0;
    uint32_t Duration   = 0;
};

class running_notes_t
{
public:
    running_notes_t() = default;

    void Reset()
    {
        _Count = 0;
    }

    void Add(uint8_t channel, uint8_t note, uint8_t velOff, uint32_t length);
    size_t Update(midi_stream_t & midiStream, uint32_t & timestamp);
    uint32_t Flush(midi_stream_t & midiStream, bool shorten);

public:
    static constexpr size_t MaxItems = 32;

    std::array<running_note_t, MaxItems> _Notes;
    size_t _Count = 0;
};

}
