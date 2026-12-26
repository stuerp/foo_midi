
/** $VER: SMFProcessor.cpp (2026.12.26) Standard MIDI File **/

#include "pch.h"

#include "SMFProcessor.h"

#include "MIDI.h"
#include "MIDIContainer.h"

#include "Exception.h"

#include <Encoding.h>

namespace smf
{

/// <summary>
/// Returns true if the data contains an SMF file.
/// </summary>
bool processor_t::IsSMF(bytes_t const & data) noexcept
{
    if (data.size() < 18)
        return false;

    if (::memcmp(data.data(), "MThd", 4) != 0)
        return false;

    if (data[4] != 0 || data[5] != 0 || data[6] != 0 || data[7] != 6)
        return false;

    const uint32_t Format = (uint32_t) ((data[8] << 8) | data[9]);

    if (Format > 2)
        return false;

    const uint32_t TrackCount = (uint32_t) ((data[10] << 8) | data[11]);

    if ((TrackCount == 0) || ((Format == 0) && (TrackCount != 1)))
        return false;

    if (data[12] == 0 && data[13] == 0)
        return false;

    if (::memcmp(&data[14], "MTrk", 4) != 0)
        return false;

    return true;
}

/// <summary>
/// Processes the data as an SMF file and returns an intialized container.
/// </summary>
bool processor_t::Process(bytes_t const & data, container_t & container)
{
    container.FileFormat = FileFormat::SMF;

    if (data.size() < 18)
        throw midi::exception("Insufficient SMF data");

    if (::memcmp(&data[0], "MThd", 4) != 0)
        throw midi::exception("Invalid SMF header chunk type");

    if (data[4] != 0 || data[5] != 0 || data[6] != 0 || data[7] != 6)
        throw midi::exception("Invalid SMF header chunk size");

    const uint32_t Format = (uint32_t) ((data[8] << 8) | data[9]);

    if (Format > 2)
        throw midi::exception(msc::FormatText("Unrecognized MIDI format: %u", Format));

    const size_t TrackCount = (size_t) ((data[10] << 8) | data[11]);

    if ((TrackCount == 0) || ((Format == 0) && (TrackCount != 1)))
        throw midi::exception("Invalid track count");

    const uint32_t TimeDivision = (uint32_t) ((data[12] << 8) | data[13]);

    if ((TimeDivision & 0x8000) == 0)
    {
        if (TimeDivision == 0)
            throw midi::exception("Invalid PPQN time division");
    }
    else
    {
        const uint8_t Frames = (uint8_t) (TimeDivision >> 8);
        const uint8_t Ticks = (uint8_t) TimeDivision;

        if ((Frames != 0xE8) && (Frames != 0xE7) && (Frames != 0xE3) && (Frames != 0xE2))
            throw midi::exception("Invalid SMPTE frame rate");

        if (Ticks == 0)
            throw midi::exception("Invalid SMPTE ticks per frame");
    }

    container.Initialize(Format, TimeDivision);

    const auto Tail = data.end();

    auto Data = data.begin() + 14;

    size_t TracksProcessed = 0;

    while (TracksProcessed < TrackCount)
    {
        if (Tail - Data < 8)
            throw midi::exception("Insufficient SMF data");

        const uint32_t ChunkSize = ((uint32_t) Data[4] << 24) | ((uint32_t) Data[5] << 16) | ((uint32_t) Data[6] << 8) | (uint32_t) Data[7];

        if ((size_t) (Tail - Data - 8) < ChunkSize)
            throw midi::exception("Insufficient SMF data");

        const bool IsTrack = (::memcmp(&Data[0], "MTrk", 4) == 0);

        Data += 8;

        const auto ChunkTail = Data + ChunkSize;

        // Only process track chunks in the stream.
        if (IsTrack)
        {
            if (!ProcessTrack(Data, ChunkTail, container))
                return false;

            ++TracksProcessed;
        }

        Data = ChunkTail; // In case not all track data gets used.
    }

    return true;
}

/// <summary>
/// Processes an SMF track.
/// </summary>
bool processor_t::ProcessTrack(iterator_t & data, iterator_t tail, container_t & container)
{
    track_t Track;

    uint32_t CurrentTime = 0;       // In ticks
    uint8_t RunningStatus = 0xFF;

    uint32_t SysExSize = 0;
    uint32_t SysExTime = 0;

    bytes_t Temp(3);

    bool FoundEndOfTrack = false;
    bool DetectedPercussionText = false;

    for (;;)
    {
        // Workaround for invalid SMF files that have tracks without an End of Track message.
        if (!_Options._IsEndOfTrackRequired && (data == tail))
            break;

        int DeltaTime = DecodeVariableLengthQuantity(data, tail);

        if (DeltaTime < 0)
            throw midi::exception("Invalid delta time");

        if (data == tail)
            throw midi::exception("Insufficient SMF data");

        if ((uint32_t) DeltaTime > UINT32_MAX - CurrentTime)
            throw midi::exception("SMF timestamp overflow");

        CurrentTime += (uint32_t) DeltaTime;

        uint8_t StatusCode = *data++;
        uint32_t BytesRead = 0;

        // Is it a data byte?
        if (StatusCode < StatusCode::NoteOff)
        {
            // Flush any pending SysEx.
            if (SysExSize > 0)
            {
                Track.AddEvent(event_t(SysExTime, event_t::Extended, 0, Temp.data(), SysExSize));
                SysExSize = 0;
            }

            if (RunningStatus == 0xFF)
                throw midi::exception("Invalid first status code");

            Temp.resize(3);

            Temp[BytesRead++] = StatusCode;

            StatusCode = RunningStatus;
        }

        // Is it a Voice Category message?
        if (StatusCode < StatusCode::SysEx)
        {
            // Flush any pending SysEx.
            if (SysExSize > 0)
            {
                Track.AddEvent(event_t(SysExTime, event_t::Extended, 0, Temp.data(), SysExSize));
                SysExSize = 0;
            }

            RunningStatus = StatusCode; // Set the running status

            if (BytesRead == 0)
            {
                if (data == tail)
                    throw midi::exception("Insufficient SMF data");

                Temp.resize(3);

                if ((*data & 0x80) != 0)
                    throw midi::exception("Invalid MIDI data byte");

                Temp[BytesRead++] = *data++;
            }

            switch (StatusCode & 0xF0)
            {
                case StatusCode::ProgramChange:
                case StatusCode::ChannelPressure:
                    break;

                default:
                {
                    if (data == tail)
                        throw midi::exception("Insufficient SMF data");

                    if ((*data & 0x80) != 0)
                        throw midi::exception("Invalid MIDI data byte");

                    Temp[BytesRead++] = *data++;
                }
            }

            const uint32_t ChannelNumber = (uint32_t) (StatusCode & 0x0F);

            // Assign percussion to channel 16 if it's first message was preceeded with meta data containing the word "drum".
            if ((ChannelNumber == 0x0F) && DetectedPercussionText)
            {
                const uint8_t SysExUseForRhythmPartCh16[] = { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x1F, 0x15, 0x02, 0x0A, 0xF7 }; // Use channel 16 for rhythm.

                Track.AddEvent(event_t(0, event_t::Extended, 0, SysExUseForRhythmPartCh16, _countof(SysExUseForRhythmPartCh16)));

                container.SetExtraPercussionChannel(ChannelNumber);

                DetectedPercussionText = false;
            }

            Track.AddEvent(event_t(CurrentTime, (event_t::event_type_t) ((StatusCode >> 4) - 8), ChannelNumber, Temp.data(), BytesRead));
        }
        else
        {
            // Is it a SysEx message?
            if (StatusCode == StatusCode::SysEx)
            {
                // Cancel the running status.
                RunningStatus = 0xFF;

                // Flush any pending SysEx.
                if (SysExSize > 0)
                {
                    Track.AddEvent(event_t(SysExTime, event_t::Extended, 0, Temp.data(), SysExSize));
                    SysExSize = 0;
                }

                const int Size = DecodeVariableLengthQuantity(data, tail);

                if (Size < 0)
                    throw midi::exception("Invalid System Exclusive event");

                if (Size > tail - data)
                    throw midi::exception("Insufficient data for System Exclusive event");

                if ((uint64_t) Size + 1 > UINT32_MAX)
                    throw midi::exception("SysEx too large");

                Temp.resize((size_t) Size + 1);

                Temp[0] = StatusCode::SysEx;

                std::copy(data, data + Size, Temp.begin() + 1);
                data += Size;

                SysExSize = (uint32_t) Size + 1;
                SysExTime = CurrentTime;

                // Flush immediately if the SysEx message is complete.
                if ((Size > 0) && (Temp[SysExSize - 1] == StatusCode::SysExEnd))
                {
                    Track.AddEvent(event_t(SysExTime, event_t::Extended, 0, Temp.data(), SysExSize));
                    SysExSize = 0;
                }
            }
            else
            if (StatusCode == StatusCode::SysExEnd)
            {
                // Cancel the running status.
                RunningStatus = 0xFF;

                // Add the SysEx continuation to the current SysEx message
                const int Size = DecodeVariableLengthQuantity(data, tail);

                if (Size < 0)
                    throw midi::exception("Invalid System Exclusive event");

                if (Size > tail - data)
                    throw midi::exception("Insufficient data for System Exclusive event continuation");

                if (SysExSize > 0)
                {
                    // Append the continuation to the pending SysEx.
                    if ((uint64_t) SysExSize + (uint64_t) Size > UINT32_MAX)
                        throw midi::exception("SysEx too large");

                    Temp.resize((size_t) SysExSize + (size_t) Size);

                    std::copy(data, data + Size, Temp.begin() + (ptrdiff_t) SysExSize);
                    data += Size;

                    SysExSize += (uint32_t) Size;

                    // Flush when the SysEx message is complete.
                    if ((Size > 0) && (Temp[SysExSize - 1] == StatusCode::SysExEnd))
                    {
                        Track.AddEvent(event_t(SysExTime, event_t::Extended, 0, Temp.data(), SysExSize));
                        SysExSize = 0;
                    }
                }
                else
                {
                    // Standalone escaped F7 event.
                    Temp.resize((size_t) Size + 1);

                    Temp[0] = StatusCode::SysExEnd;

                    std::copy(data, data + Size, Temp.begin() + 1);
                    data += Size;

                    Track.AddEvent(event_t(CurrentTime, event_t::Extended, 0, Temp.data(), (size_t) Size + 1));
                }
            }
            else
            if (StatusCode == StatusCode::MetaData)
            {
                // Flush any pending SysEx.
                if (SysExSize > 0)
                {
                    Track.AddEvent(event_t(SysExTime, event_t::Extended, 0, Temp.data(), SysExSize));
                    SysExSize = 0;
                }

                if (data == tail)
                    throw midi::exception("Insufficient data for meta data event");

                const uint8_t MetaDataType = *data++;

                if (MetaDataType > MetaDataType::SequencerSpecific)
                    throw midi::exception("Invalid meta data type");

                int Size = DecodeVariableLengthQuantity(data, tail);

                if (Size < 0)
                    throw midi::exception("Invalid meta data event");

                if (Size > tail - data)
                    throw midi::exception("Insufficient data for meta data event");

                // Remember when the track or instrument name contains the word "drum". We'll need it later.
                if (_Options._DetectExtraPercussionChannel && ((MetaDataType == MetaDataType::Text) || (MetaDataType == MetaDataType::TrackName) || (MetaDataType == MetaDataType::InstrumentName)))
                {
                    const char * p = (const char *) &data[0];

                    for (int n = Size; n > 3; --n, p++)
                    {
                        if (::_strnicmp(p, "drum", 4) == 0)
                        {
                            DetectedPercussionText = true;
                            break;
                        }
                    }
                }

                if ((MetaDataType == MetaDataType::EndOfTrack) && (Size != 0))
                    throw midi::exception("Invalid End of Track event");

                {
                    Temp.resize((size_t)(Size + 2));

                    Temp[0] = StatusCode::MetaData;
                    Temp[1] = MetaDataType;

                    std::copy(data, data + Size, Temp.begin() + 2);
                    data += Size;

                    if ((MetaDataType != MetaDataType::MIDIPort) || ((MetaDataType == MetaDataType::MIDIPort) && Track.IsPortSet()))
                        Track.AddEvent(event_t(CurrentTime, event_t::Extended, 0, Temp.data(), (size_t) (Size + 2)));
                    else
                        Track.AddEventToStart(event_t(0, event_t::Extended, 0, Temp.data(), (size_t) (Size + 2)));
                }

                // Mandatory, Marks the end of the track.
                if (MetaDataType == MetaDataType::EndOfTrack)
                {
                    FoundEndOfTrack = true;
                    break;
                }
            }
            else

            // Is it a RealTime Category message?
            if ((StatusCode::SysExEnd < StatusCode) && (StatusCode < StatusCode::MetaData)) // Sequencer specific events, single byte.
            {
                Temp[0] = StatusCode;

                Track.AddEvent(event_t(CurrentTime, event_t::Extended, 0, Temp.data(), 1));
            }
            else
                throw midi::exception("Invalid status code");
        }
    }

    // Flush a pending SysEx.
    if (SysExSize > 0)
    {
        Track.AddEvent(event_t(SysExTime, event_t::Extended, 0, Temp.data(), SysExSize));

        SysExSize = 0;
    }

    if (!FoundEndOfTrack)
    {
        const uint8_t EventData[] = { StatusCode::MetaData, MetaDataType::EndOfTrack };

        Track.AddEvent(event_t(CurrentTime, event_t::Extended, 0, EventData, _countof(EventData)));
    }

    container.AddTrack(Track);

    return true;
}

}
