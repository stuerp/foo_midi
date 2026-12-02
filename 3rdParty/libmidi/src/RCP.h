
/** $VER: RCP.h (2026.12.02) P. Stuer - Based on Valley Bell's rpc2mid (https://github.com/ValleyBell/MidiConverters). **/

#pragma once

#include "pch.h"

#include <array>

#include <MIDI.h>

#pragma warning(disable: 4820) // x bytes padding added after data member 'y'

namespace rcp
{

uint16_t GetTrimmedLength(const char * data, uint16_t size, char trimChar, bool leaveLast);

/// <summary>
/// 
/// </summary>
struct buffer_t
{
    uint8_t * Data = nullptr;
    uint32_t Size = 0;

    buffer_t() = default;

    buffer_t(uint32_t size)
    {
        Data = (uint8_t *) ::malloc(size);
        Size = size;
    }

    buffer_t & operator =(const buffer_t & other)
    {
        Copy(other.Data, other.Size);

        return *this;
    }

    virtual ~buffer_t()
    {
        Reset();
    }

    void Copy(const void * data, size_t size)
    {
        if ((data == nullptr) || (size == 0))
            return;

        if (Data != nullptr)
            ::free(Data);

        Data = (uint8_t *) ::malloc(size);
        Size = (uint32_t) size;

        if (Data != nullptr)
            ::memcpy(Data, data, Size);
    }

    void Grow(uint32_t size)
    {
        void * NewData = ::realloc(Data, size);

        if (NewData != nullptr)
        {
            Data = (uint8_t *) NewData;
            Size = size;
        }
    }

    void ReadFile(const wchar_t * filePath)
    {
        FILE * fp = nullptr;

        if (::_wfopen_s(&fp, filePath, L"rb") != 0)
            throw std::runtime_error(std::format("Failed to open \"{}\" for reading: error {}", msc::WideToUTF8(filePath).c_str(), errno));

        if (fp != nullptr)
        {
            ::fseek(fp, 0, SEEK_END);

            Size = (uint32_t) std::min(::ftell(fp), (long) 0x100000);

            ::fseek(fp, 0, SEEK_SET);

            Data = (uint8_t *) ::malloc(Size);

            if (Data != nullptr)
                ::fread(Data, 1, Size, fp);

            ::fclose(fp);
        }
    }

    void WriteFile(const wchar_t * filePath) const
    {
        FILE * fp = nullptr;

        if (::_wfopen_s(&fp, filePath, L"wb") != 0)
            throw std::runtime_error(std::format("Failed to open \"{}\" for writing: error {}", msc::WideToUTF8(filePath).c_str(), errno));

        if (fp != nullptr)
        {
            ::fwrite(Data, 1, Size, fp);

            ::fclose(fp);
        }
    }

 private:
    void Reset()
    {
        if (Data == nullptr)
            return;

        ::free(Data);

        Data = nullptr;
        Size = 0;
    }
};

/// <summary>
/// 
/// </summary>
inline uint16_t ReadLE16(const uint8_t * data)
{
    return (uint16_t) ((data[1] << 8) | (data[0] << 0));
}

/// <summary>
/// 
/// </summary>
inline uint32_t ReadLE32(const uint8_t * data)
{
    return (uint32_t) ((data[3] << 24) | (data[2] << 16) | (data[1] << 8) | (data[0] << 0));
}

/// <summary>
/// 
/// </summary>
struct running_note_t
{
    uint8_t Channel     = 0;
    uint8_t Code        = 0;
    uint8_t Velocity    = 0;
    uint32_t Duration   = 0;
};

class midi_stream_t;

/// <summary>
/// 
/// </summary>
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

/// <summary>
/// 
/// </summary>
class midi_stream_t
{
public:
    midi_stream_t(uint32_t size) : _Size(size)
    {
        _Data = (uint8_t *) ::malloc(_Size);
    }

    virtual ~midi_stream_t()
    {
        if (_Data == nullptr)
            return;

        ::free(_Data);

        _Data = nullptr;
        _Size = 0;
        _Offs = 0;
    }

    void Reset()
    {
        _Offs = 0;
    }

    uint32_t GetTicksPerQuarter() const noexcept
    {
        return _TPQN;
    }

    uint32_t GetTempo() const noexcept { return _Tempo; }
    void SetTempo(uint32_t tempo) noexcept { _Tempo = tempo; }

    uint32_t GetDuration() const noexcept { return _Duration; }
    void SetDuration(uint32_t duration) noexcept { _Duration = duration; }

    uint8_t GetChannel() const noexcept { return _Channel; }
    void SetChannel(uint8_t channel) noexcept { _Channel = channel; }

    void WriteMIDIHeader(uint16_t format, uint16_t trackCount, uint16_t ticksPerBeat)
    {
        Ensure(0x08 + 0x06);

        WriteBE32(0x4D546864);      // write 'MThd'
        WriteBE32(0x00000006);      // Header Length

        WriteBE16(format);          // MIDI Format (0/1/2)
        WriteBE16(trackCount);      // number of tracks
        WriteBE16(ticksPerBeat);    // Ticks per Quarter Note

        _TPQN = ticksPerBeat;
    }

    void BeginWriteMIDITrack()
    {
        Ensure(8);

        WriteBE32(0x4D54726B);      // write 'MTrk'
        WriteBE32(0x00000000);      // The correct timestamp will be written later.

        _TrackStart     = _Offs;
        _Duration       = 0;
        _RunningStatus  = 0x00;
    }

    void EndWriteMIDITrack()
    {
        const uint32_t Size = _Offs - _TrackStart;

        uint8_t * p = &_Data[_TrackStart - 0x04];

        *p++ = (Size >> 24) & 0xFF;
        *p++ = (Size >> 16) & 0xFF;
        *p++ = (Size >>  8) & 0xFF;
        *p++ = (Size >>  0) & 0xFF;
    }

    void WriteEvent(midi::StatusCode statusCode, uint8_t value1, uint8_t value2)
    {
        _RunningStatus = 0;

        WriteEventInternal(statusCode, value1, value2);
    }

    void WriteEvent(midi::StatusCode statusCode, const uint8_t * data, uint32_t size)
    {
        WriteTimestamp();

        Ensure(1 + 4 + size); // Worst case: 4 bytes of data length

        _RunningStatus = 0x00;

        Add((uint8_t) statusCode);

        WriteVariableLengthQuantity(size);

        Add(data, size);
    }

    void WriteMetaEvent(midi::MetaDataType type, uint32_t value, uint32_t size)
    {
        uint8_t Data[4]
        {
            (value >> 24) & 0xFF,
            (value >> 16) & 0xFF,
            (value >>  8) & 0xFF,
            (value >>  0) & 0xFF
        };

        WriteMetaEvent(type, Data + (4 - size), size);
    }

    void WriteMetaEvent(midi::MetaDataType type, const void * data, uint32_t size)
    {
        WriteTimestamp();

        Ensure(2 + 5 + size); // Worst case: 5 bytes of data length.

        _RunningStatus = 0x00;

        Add(midi::StatusCode::MetaData);
        Add((uint8_t) type);

        WriteVariableLengthQuantity(size);

        Add((const uint8_t *) data, size);
    }

    void WriteMetaEvent(midi::MetaDataType type, const char * text)
    {
        WriteMetaEvent(type, text, (uint32_t) ::strlen(text));
    }

    void WriteVariableLengthQuantity(uint32_t quantity)
    {
        uint8_t Size = 0;

        {
            // Determine the number of required bytes.
            {
                uint32_t t = quantity;

                do
                {
                    t >>= 7;
                    Size++;
                }
                while (t != 0);
            }

            assert(Size != 0);

            Ensure(Size);
        }

        _Offs += Size;

        {
            uint8_t * q = _Data + _Offs - 1;

            uint8_t * p = q;
            {
                uint32_t t = quantity;

                do
                {
                    *p-- = 0x80 | (t & 0x7F);
                    t >>= 7;
                }
                while (t != 0);
            }

            *q &= 0x7F; // All bytes but the first one should have bit 7 set.
        }
    }

    void WriteRolandSysEx(const uint8_t * syxHdr, uint32_t address, const uint8_t * data, uint32_t size, uint8_t flags);

    void WriteRolandSysEx(const uint8_t * syxHdr, uint32_t address, const uint8_t * data, uint32_t size, uint8_t flags, uint32_t blockSize);

    void Add(uint8_t value) noexcept
    {
        _Data[_Offs++] = value;
    }

    const uint8_t * GetData() const noexcept { return _Data; }

    uint32_t GetOffs() const noexcept { return _Offs; }

    void Ensure(uint32_t bytesNeeded)
    {
        const uint32_t NewOffs = _Offs + bytesNeeded;

        if (NewOffs <= _Size)
            return;

        constexpr uint32_t ChunkSize = 0x8000;

        size_t NewSize = _Size;

        while (NewOffs > NewSize)
            NewSize += ChunkSize;

        void * NewData = ::realloc(_Data, NewSize);

        if (NewData != nullptr)
        {
            _Data = (uint8_t *) NewData;
            _Size = (uint32_t) NewSize;
        }
    }

private:
    uint8_t HandleDuration(midi_stream_t * stream, uint32_t & duration)
    {
        stream->_TickCount += duration;

        RunningNotes.Update(*stream, duration);

        if (duration != 0)
        {
            for (uint16_t i = 0; i < RunningNotes._Count; ++i)
            {
                assert(RunningNotes._Notes[i].Duration > duration);

                RunningNotes._Notes[i].Duration -= duration;
            }
        }

        return 0;
    }

    void WriteTimestamp()
    {
        if (HandleDuration(this, _Duration))
            return;

        WriteVariableLengthQuantity(_Duration);

        _Duration = 0;
    }

    void WriteEventInternal(midi::StatusCode statusCode, uint8_t value1, uint8_t value2)
    {
        WriteTimestamp();

        Ensure(3);

        const uint8_t Status = (uint8_t) (statusCode | _Channel);

        switch (statusCode & 0xF0)
        {
            case midi::NoteOff:
            case midi::NoteOn:
            case midi::KeyPressure:
            case midi::ControlChange:
            case midi::PitchBendChange:
            {
                // Only add the status if it is different from the running status.
                if (_RunningStatus != Status)
                {
                    _RunningStatus = Status;

                    Add(Status);
                }

                Add(value1);
                Add(value2);
                break;
            }

            case midi::ProgramChange:
            case midi::ChannelPressure:
            {
                // Only add the status if it is different from the running status.
                if (_RunningStatus != Status)
                {
                    _RunningStatus = Status;

                    Add(Status);
                }

                Add(value1);
                break;
            }

            case midi::SysEx: // Meta Event: Track End
            {
                _RunningStatus = 0;

                Add((uint8_t) statusCode);
                Add(value1);
                Add(value2);
                break;
            }

            default:
                break;
        }
    }

    void WriteBE32(uint32_t value)
    {
        Add((value >> 24) & 0xFF);
        Add((value >> 16) & 0xFF);
        Add((value >>  8) & 0xFF);
        Add( value        & 0xFF);
    }

    void WriteBE16(uint16_t value)
    {
        Add((value >> 8) & 0xFFu);
        Add( value       & 0xFFu);
    }

    void Add(const uint8_t * data, uint32_t size) noexcept
    {
        ::memcpy(_Data + _Offs, data, size);
        _Offs += size;
    }

public:
    uint32_t _TickCount = 0;

    running_notes_t RunningNotes;

private:
    uint8_t * _Data         = nullptr;
    uint32_t _Size          = 0;
    uint32_t _Offs          = 0;

    uint32_t _TPQN          = 0;    // Ticks per quarter note
    uint32_t _Tempo         = 500'000;

    uint8_t  _RunningStatus = 0;
    uint8_t  _Channel       = 0;
    uint32_t _Duration      = 0;    // Duration of the current note
    uint32_t _TrackStart    = 0;    // Offset in the track data in the MIDI data
};

/// <summary>
/// 
/// </summary>
class options_t
{
public:
    uint16_t RCPLoopExpansion = 2;

    bool WriteBarMarkers = false;
    bool WriteSysExNames = false;
    bool ExpandLoops = true;
    bool WolfteamLoopMode = false;
    bool KeepMutedChannels = false;
    bool IncludeControlData = true;
};

/// <summary>
/// 
/// </summary>
class string_t
{
public:
    string_t() = default;

    uint32_t Assign(const uint8_t * data, uint16_t size)
    {
        Data = (const char *) data;
        Size = size;

        Len = GetTrimmedLength(Data, Size, ' ', false);

        return size;
    }

    uint32_t AssignSpecial(const uint8_t * data, uint16_t size)
    {
        Data = (const char *) data;
        Size = size;

        // special trimming used for file names
        const char * Tail = (const char *) ::memchr(Data, '\0', Size);

        Len = (Tail != nullptr) ? (uint16_t) (Tail - Data) : Size; // Stop at first '\0'.

        Len = GetTrimmedLength(Data, Len, ' ', false); // Trim spaces.

        return size;
    }

public:
    const char * Data = nullptr;
    uint16_t Size = 0;
    uint16_t Len = 0; // Length after trimming
};

/// <summary>
/// 
/// </summary>
class sysex_t
{
public:
    string_t Name;
    const uint8_t * Data = nullptr;
    uint32_t Size = 0;
};

/// <summary>
/// 
/// </summary>
class track_t
{
public:
    size_t Offset;
    uint32_t Size;
    uint32_t Duration;      // In ticks

    size_t LoopStartOffs;   // Offset of the start of the loop
    uint32_t LoopStartTick; // Tick of the start of the loop
    uint16_t LoopCount;     // Number of loops
};

/// <summary>
/// 
/// </summary>
class rcp_t
{
public:
    rcp_t(const options_t & options) : _Options(options) { }

    rcp_t(const rcp_t &) = delete;
    rcp_t(const rcp_t &&) = delete;

    rcp_t & operator=(const rcp_t &) = delete;
    rcp_t & operator=(rcp_t &&) = delete;

    void ParseTrack(const uint8_t * data, uint32_t size, size_t offset, track_t * track) const;
    void ConvertTrack(const uint8_t * data, uint32_t size, size_t & offset, track_t * track, midi_stream_t & midiStream) const;

private:
    uint16_t GetCommandListSize(const uint8_t * data, uint32_t size, size_t offset, uint8_t flags) const noexcept;
    uint16_t GetCommandList(const uint8_t * srcData, uint32_t srcSize, size_t & srcOffset, uint8_t * dstData, uint32_t dstSize, uint8_t flags) const noexcept;

public:
    uint8_t _Version            = 0;
    uint16_t _TrackCount        = 0;
    uint16_t _TicksPerQuarter   = 0;
    uint16_t _Tempo             = 0;
    uint8_t _BPMNumerator       = 0;
    uint8_t _BPMDenominator     = 0;
    uint8_t _KeySignature       = 0;
    int8_t _GlobalTransposition = 0;
    uint16_t _CommentSize       = 0;

    string_t _Title;
    string_t _Comments;
    string_t _CM6FileName;
    string_t _GSD1FileName;
    string_t _GSD2FileName;

    sysex_t _SysEx[8] = { };

private:
    const options_t & _Options;
};

/// <summary>
/// 
/// </summary>
class cm6_t
{
public:
    cm6_t() = default;

    void Read(const buffer_t & cm6Data);

public:
    uint8_t DeviceType = 0; // 0 - MT-32, 3 - CM-64
    string_t Comment;

    // MT-32 (LA) data
    const uint8_t * laSystem        = nullptr;
    const uint8_t * laChnVol        = nullptr;
    const uint8_t * laPatchTemp     = nullptr;
    const uint8_t * laRhythmTemp    = nullptr;
    const uint8_t * laTimbreTemp    = nullptr;
    const uint8_t * laPatchMem      = nullptr;
    const uint8_t * laTimbreMem     = nullptr;

    // CM-32P (PCM) data
    const uint8_t * pcmPatchTemp    = nullptr;
    const uint8_t * pcmPatchMem     = nullptr;
    const uint8_t * pcmSystem       = nullptr;
    const uint8_t * pcmChnVol       = nullptr;

private:
    buffer_t _Data;
};

/// <summary>
/// 
/// </summary>
class gsd_t
{
public:
    gsd_t() = default;

    void Read(const buffer_t & gsdData);

public:
    const uint8_t * sysParams       = nullptr;
    const uint8_t * reverbParams    = nullptr;
    const uint8_t * chorusParams    = nullptr;
    const uint8_t * partParams      = nullptr;
    const uint8_t * drumSetup       = nullptr;
    const uint8_t * masterTune      = nullptr;

private:
    buffer_t _Data;
};

/// <summary>
/// 
/// </summary>
class converter_t
{
public:
    void SetFilePath(const std::wstring & filePath) noexcept { _FilePath = filePath; }

    void ToSMF(const buffer_t & srcData, buffer_t & dstData, const std::wstring & dstType = L"mid");

    void ConvertSequence(const buffer_t & rcpData, buffer_t & midData);
    void ConvertControl(const buffer_t & rcpData, buffer_t & midData, uint8_t fileType, uint8_t outMode);

    void Convert(const cm6_t & cm6File, midi_stream_t & midiStream, uint8_t mode);
    void Convert(const gsd_t & gsdFile, midi_stream_t & midiStream, uint8_t mode);

    static uint8_t GetFileType(const buffer_t & rcpData) noexcept;

private:
    static uint16_t BalanceTrackTimes(std::vector<track_t> & rcpTracks, uint32_t minLoopTicks, uint8_t verbose);
    static uint8_t HandleDuration(midi_stream_t * stream, uint32_t & duration);

    /// <summary>
    /// Gets the address of the file name in the specified file path.
    /// </summary>
    static const wchar_t * GetFileName(const wchar_t * filePath)
    {
        const wchar_t * Sep1 = ::wcsrchr(filePath, '/');
        const wchar_t * Sep2 = ::wcsrchr(filePath, '\\');

        if (Sep1 == nullptr)
            Sep1 = Sep2;
        else
        if ((Sep2 != nullptr) && (Sep2 > Sep1))
            Sep1 = Sep2;

        return (Sep1 != nullptr) ? (Sep1 + 1) : filePath;
    }

public:
    options_t _Options;

    std::wstring _FilePath;
};

}
