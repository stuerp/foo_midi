
/** $VER: RCP.cpp (2026.12.30) P. Stuer - Based on Valley Bell's rpc2mid (https://github.com/ValleyBell/MidiConverters). **/

#include "pch.h"

#include <array>
#include <filesystem>
#include <format>
#include <print>          // C++23 std::print / std::println

#include "RCP.h"

#include <MIDI.h>

#pragma warning(disable: 4820) // x bytes padding added after data member 'y'

namespace rcp
{

constexpr uint8_t MCMD_INI_EXCLUDE  = 0x00; // Exclude initial command
constexpr uint8_t MCMD_INI_INCLUDE  = 0x01; // Include initial command
constexpr uint8_t MCMD_RET_DATASIZE = 0x02; // Return number of data bytes

constexpr uint8_t SYXOPT_DELAY = 0x01;  // Insert a delay after a SysEx in the MIDI stream.

static const uint8_t SysExHeaderMT32[] = { 0x41, 0x10, 0x16, 0x12 };
static const uint8_t SysExHeaderSC55[] = { 0x41, 0x10, 0x42, 0x12 };
static const uint8_t MT32PatchChange[] = { 0xFF, 0xFF, 0x18, 0x32, 0x0C, 0x00, 0x01 };

static void RCP2MIDITimeSignature(uint8_t numerator, uint8_t denominator, uint8_t buffer[4]);
static void RCP2MIDIKeySignature(uint8_t keySignature, uint8_t data[2]);
static uint8_t Log2(uint32_t value);
static uint16_t ConvertRCPSysExToMIDISysEx(const uint8_t * srcData, uint16_t srcSize, uint8_t * dstData, uint8_t param1, uint8_t param2, uint8_t channel);

struct loop_t
{
    size_t ParentOffset;
    size_t StartOffset; // Offset of the loop data
    uint32_t StartTick; // Tick count when the loop starts.
    uint32_t Count;
};

/// <summary>
/// Returns the length of the byte array after removing trailing occurrences of <paramref name="trimChar"/>. Optionally preserves one trailing occurrence.
/// </summary>
uint16_t GetTrimmedLength(const char * data, uint16_t size, char trimChar, bool leaveLast)
{
    uint16_t i;

    for (i = size; i > 0; --i)
    {
        if (data[i - 1] != trimChar)
            break;
    }

    if (leaveLast && (i < size))
        i++;

    return i;
}

/// <summary>
/// Converts RCP BPM to MIDI ticks.
/// </summary>
inline uint32_t BPM2Ticks(uint16_t bpm, uint8_t scale)
{
    return ((uint64_t) (60'000'000u) * 64u) / (uint32_t) (bpm * scale);
}

/// <summary>
/// Writes a Roland SysEx message in blocks.
/// </summary>
void midi_stream_t::WriteRolandSysEx(const uint8_t * syxHdr, uint32_t address, const uint8_t * data, uint32_t size, uint8_t flags, uint32_t blockSize)
{
    uint32_t Data = ((address & 0x00007F) >> 0) | ((address & 0x007F00) >> 1) | ((address & 0x7F0000) >> 2);

    for (uint32_t Offs = 0; Offs < size; )
    {
        const uint32_t Size    = std::min(size - Offs, blockSize);
        const uint32_t SyxOffs = ((Data & 0x00007F) << 0) | ((Data & 0x003F80) << 1) | ((Data & 0x1FC000) << 2);

        WriteRolandSysEx(syxHdr, SyxOffs, data + Offs, Size, flags);

        Data += Size;
        Offs += Size;
    }
}

/// <summary>
/// Writes a Roland SysEx message.
/// </summary>
void midi_stream_t::WriteRolandSysEx(const uint8_t * syxHdr, uint32_t address, const uint8_t * data, uint32_t size, uint8_t flags)
{
    const uint32_t Size = 0x09 + size;

    WriteTimestamp();

    Ensure(1 + 4 + Size); // Worst case: 4 bytes of data length

    _Data[_Offs++] = 0xF0;

    WriteVariableLengthQuantity(Size);

    _Data[_Offs + 0x00] = syxHdr[0];
    _Data[_Offs + 0x01] = syxHdr[1];
    _Data[_Offs + 0x02] = syxHdr[2];
    _Data[_Offs + 0x03] = syxHdr[3];

    _Data[_Offs + 0x04] = (address >> 16) & 0x7F;
    _Data[_Offs + 0x05] = (address >>  8) & 0x7F;
    _Data[_Offs + 0x06] = (address >>  0) & 0x7F;

    ::memcpy(_Data.data() + (_Offs + 0x07), data, size);

    {
        uint8_t Checksum = 0;

        for (uint32_t i = 0x04; i < 0x07 + size; ++i)
            Checksum += _Data[_Offs + i];

        _Data[_Offs + (size + 0x07)] = (uint8_t) ((-Checksum) & 0x7F);
    }

    _Data[_Offs + (size + 0x08)] = 0xF7;

    _Offs += Size;

    const auto MulDivCeil = [](uint32_t val, uint32_t mul, uint32_t div) -> uint32_t
    {
        return (uint32_t) ((((uint64_t) val * mul) + (div - 1u)) / div);
    };

    if (flags & SYXOPT_DELAY)
        _Duration += MulDivCeil(1 + Size, _TPQN * 320, _Tempo); // F0 status code + data size
}

/// <summary>
/// Adds a note event to the "running notes" list, so that Note Off events can be inserted automatically by Check() while processing delays.
/// "length" specifies the number of ticks after which the note is turned off.
/// "velocity" specifies the velocity for the Note Off event. A value of 0x80 results in Note On with velocity 0.
/// Returns a pointer to the inserted struct or NULL if (NoteCnt >= NoteMax).
/// </summary>
void running_notes_t::Add(uint8_t channel, uint8_t note, uint8_t velocity, uint32_t duration)
{
    if (_Count >= MaxItems)
        return;

    running_note_t & rn = _Notes[_Count++];

    rn.Channel  = channel;
    rn.Code     = note;
    rn.Velocity = velocity;
    rn.Duration = duration;
}

// Checks, if any note expires within the N ticks specified by the "duration" parameter and
// insert respective Note Off events. In that case "duration" will be reduced.
// Call this function from the delay handler and before extending notes.
// Returns the number of expired notes.
size_t running_notes_t::Update(midi_stream_t & stream, uint32_t & duration)
{
    size_t ExpiredNotes = 0;

    while (_Count > 0)
    {
        uint32_t NewDuration = duration + 1;

        // 1. Check if we're going beyond a note's timeout.
        for (size_t i = 0; i < _Count; ++i)
        {
            running_note_t & n = _Notes[i];

            if (n.Duration < NewDuration)
                NewDuration = n.Duration;
        }

        if (NewDuration > duration)
            break; // The note is still playing. Continue processing the event.

        // 2. Advance all notes by X ticks.
        for (size_t i = 0; i < _Count; ++i)
            _Notes[i].Duration -= NewDuration;

        duration -= NewDuration;

        // 3. Send NoteOff for expired notes.
        for (size_t i = 0; i < _Count; ++i)
        {
            running_note_t & rn = _Notes[i];

            if (rn.Duration > 0)
                continue;

            {
                stream.WriteVariableLengthQuantity(NewDuration);

                NewDuration = 0;

                stream.Ensure(3);

                if (rn.Velocity < 0x80)
                {
                    stream.Add((uint8_t) (midi::NoteOff | rn.Channel));
                    stream.Add(rn.Code);
                    stream.Add(rn.Velocity);
                }
                else
                {
                    stream.Add((uint8_t) (midi::NoteOn | rn.Channel));
                    stream.Add(rn.Code);
                    stream.Add(0);
                }
            }

            ++ExpiredNotes;

            if (--_Count == 0)
                break;

            ::memmove(&rn, &_Notes[(size_t) i + 1], ((size_t) _Count - i) * sizeof(running_note_t));
            i--;
        }
    }

    return ExpiredNotes;
}

// Writes Note Off events for all running notes.
// "cutNotes" = false -> all notes are played fully (even if "delay" is smaller than the longest note)
// "cutNotes" = true -> notes playing after "delay" ticks are cut there
uint32_t running_notes_t::Flush(midi_stream_t & stream, bool shorten)
{
    uint32_t Duration = stream.GetDuration();

    for (uint16_t i = 0; i < _Count; ++i)
    {
        if (_Notes[i].Duration > Duration)
        {
            if (shorten)
                _Notes[i].Duration = Duration; // Cut all notes at timestamp.
            else
                Duration = _Notes[i].Duration; // Remember the highest timestamp.
        }
    }

    Update(stream, Duration);

    return Duration;
}

/// <summary>
/// Reads a file completely into a byte vector.
/// </summary>
void ReadFile(const wchar_t * filePath, std::vector<uint8_t> & buffer)
{
    FILE * fp = nullptr;

    if (::_wfopen_s(&fp, filePath, L"rb") != 0)
        throw std::runtime_error(std::format("Failed to open \"{}\" for reading: error {}", msc::WideToUTF8(filePath).c_str(), errno));

    if (fp == nullptr)
        return;

    ::fseek(fp, 0, SEEK_END);

    const auto Size = (uint32_t) std::min(::ftell(fp), (long) 0x100000);

    ::fseek(fp, 0, SEEK_SET);

    buffer.resize(Size);

    ::fread(buffer.data(), 1, Size, fp);

    ::fclose(fp);
}

/// <summary>
/// Initializes the GS data from a byte vector.
/// </summary>
void gsd_t::Initialize(const std::vector<uint8_t> & data)
{
    const uint8_t FileType = converter_t::GetFileType(data);

    if (FileType != 0x11)
        throw std::runtime_error("Invalid GSD control file");

    if (data.size() < 0x0A71)
        throw std::runtime_error("Insufficient data");

    _Data = data;

    System       = &_Data[0x0020]; // System area
    ReverbParams = &_Data[0x0027]; // Reverb parameters
    ChorusParams = &_Data[0x002E]; // Chorus parameters
    PartParams   = &_Data[0x0036]; // 16 part records, 16 x 0x7A
    DrumSetup    = &_Data[0x07D6]; // 2 drum-setup records, 2 x 0x14C
    MasterTune   = &_Data[0x0A6E]; // Master-tuning data
}

/// <summary>
/// 
/// </summary>
static void ConvertBytes2Nibbles(const uint8_t * srcData, size_t srcSize, uint8_t * dstData)
{
    for (size_t i = 0; i < srcSize; ++i)
    {
        dstData[i * 2 + 0] = (uint8_t) ((srcData[i] >> 4) & 0x0F);
        dstData[i * 2 + 1] = (uint8_t) ((srcData[i] >> 0) & 0x0F);
    }
}

/// <summary>
/// 
/// </summary>
static void ConvertParameter2Bulk(const uint8_t * srcData, uint8_t * dstData)
{
    uint8_t Part[0x70] = { };

    Part[0x00] = srcData[0x00]; // Bank MSB
    Part[0x01] = srcData[0x01]; // Tone number

    // Rx. Pitch Bend / Ch. Pressure / Program Change / Control Change / Poly Pressure / Note Message / RPN / NRPN
    Part[0x02] = 0x00;

    for (uint8_t i = 0; i < 8; i++)
        Part[0x02] |= (srcData[0x03 + i] & 0x01) << (7 - i);

    // Rx. Modulation/Volume/Panpot/Expression/Hold 1 (Sustain)/Portamento/SostenutoSoft Pedal
    Part[0x03] = 0x00;

    for (size_t i = 0; i < 8; i++)
        Part[0x03] |= (srcData[0x0B + i] & 0x01) << (7 - i);

    Part[0x04] = srcData[0x02]; // Rx. Channel

    Part[0x05]  = (uint8_t) ((srcData[0x13] & 0x01) << 7); // Mono/Poly Mode
    Part[0x05] |= ((srcData[0x15] & 0x03) << 5) | (srcData[0x15] ? 0x10 : 0x00); // Rhythm Part Mode
    Part[0x05] |=  (srcData[0x14] & 0x03) << 0; // Assign Mode

    Part[0x06]  =   srcData[0x16]; // Pitch Key Shift
    Part[0x07]  = (uint8_t) (((srcData[0x17] & 0x0F) << 4) | (srcData[0x18] & 0x0F)); // Pitch Offset Fine
    Part[0x08]  =   srcData[0x19]; // Part Level
    Part[0x09]  =   srcData[0x1C]; // Part Panpot
    Part[0x0A]  =   srcData[0x1B]; // Velocity Sense Offset
    Part[0x0B]  =   srcData[0x1A]; // Velocity Sense Depth
    Part[0x0C]  =   srcData[0x1D]; // Key Range Low
    Part[0x0D]  =   srcData[0x1E]; // Key Range High

    // Chorus Send Depth/Reverb Send Depth/Tone Modify 1-8
    for (size_t i = 0x00; i < 0x0A; i++)
        Part[0x0E + i] = srcData[0x21 + i];

    Part[0x18] = 0x00;
    Part[0x19] = 0x00;

    // Scale Tuning C to B
    for (size_t i = 0; i < 12; ++i)
        Part[0x1A + i] = srcData[0x2B + i];

    Part[0x26] = srcData[0x1F]; // CC1 Controller Number
    Part[0x27] = srcData[0x20]; // CC2 Controller Number

    // Destination Controllers
    for (size_t i = 0; i < 6; ++i) // Each controller
    {
        uint8_t srcPos = (uint8_t) (0x37 + ((uint8_t) i * 0x0B));
        uint8_t dstPos = (uint8_t) (0x28 + ((uint8_t) i * 0x0C));

        for (uint8_t j = 0; j < 3; ++j)
            Part[dstPos + 0x00 + j] = srcData[srcPos + 0x00 + j];

        Part[dstPos + 0x03] = (uint8_t) ((i == 2 || i == 3) ? 0x40 : 0x00); // Verified with Recomposer 3.0 PC-98

        for (uint8_t j = 0; j < 8; ++j)
            Part[dstPos + 0x04 + j] = srcData[srcPos + 0x03 + j];
    }

    ConvertBytes2Nibbles(Part, sizeof(Part), dstData);
}

/// <summary>
/// Initializes the CM6 data from a byte vector.
/// </summary>
void cm6_t::Initialize(const std::vector<uint8_t> & data)
{
    const uint8_t FileType = converter_t::GetFileType(data);

    if (FileType != 0x10)
        throw std::runtime_error("Invalid CM6 control file");

    if (data.size() < 0x5849)
        throw std::runtime_error("Insufficient data");

    _Data = data;

    DeviceType = _Data[0x001A];

    Comment.Assign(&_Data[0x0040], 0x40);

    // LA (Linear Arithmetic synthesis), Roland’s synthesis method used by the CM-32L / MT-32 compatible half of the CM-64.
    CM32LSystem         = &_Data[0x0080]; // LA system area
    CM32LChannelVolumes = &_Data[0x0097]; // 9 bytes, 1 volume byte per LA part (8 melodic + 1 rhythm)
    CM32LTempPatches    = &_Data[0x00A0]; // 9 x 16 byte records
    CM32LTempRhythm     = &_Data[0x0130]; // 85 x 4 bytes for MIDI notes 24 through 108: Timbre / Output Level / Panpot / ReverbSwitch
    CM32LTempTimbres    = &_Data[0x0284]; // 8 x 246 byte records
    CM32LPatchMemory    = &_Data[0x0A34]; // 128 x 8 byte records: TimbreGroup / TimbreNumber / KeyShift / FineTune / BendRange / AssignMode / ReverbSwitch / Reserved
    CM32LTimbreMemory   = &_Data[0x0E34]; // 64 x 256 byte records

    // CM-32P
    CM32PTempPatches    = &_Data[0x4E34]; // 6 x 21 byte records, 1 per CM-32P part
    CM32PPatchMemory    = &_Data[0x4EB2]; // 128 x 19 byte records, 128 PCM patches
    CM32PSystem         = &_Data[0x5832]; // CM-32P global/system data
    CM32PChannelVolumes = &_Data[0x5843]; // 6 bytes, 1 volume byte per PCM part
}

/// <summary>
/// Converts the RCP data.
/// </summary>
void converter_t::ToSMF(const std::vector<uint8_t> & srcData, std::vector<uint8_t> & dstData, const std::wstring & dstType)
{
    uint8_t FileType = converter_t::GetFileType(srcData);

    if (FileType < 0x10)
    {
        try
        {
            ConvertSequence(srcData, dstData);
        }
        catch (std::exception & e)
        {
            throw std::runtime_error(std::string("Recomposer sequence file conversion failed: ") + e.what());
        }
    }
    else
    if (FileType < 0x20)
    {
        uint8_t Mode;

        if (::_wcsicmp(dstType.c_str(), L"syx") == 0)
            Mode = 0x00;
        else
        if (::_wcsicmp(dstType.c_str(), L"mid") == 0)
            Mode = 0x01;
        else
            throw std::runtime_error(std::string("Unknown output format: ") + msc::WideToUTF8(dstType));

        try
        {
            ConvertControl(srcData, dstData, FileType, Mode);
        }
        catch (std::exception & e)
        {
            throw std::runtime_error(std::string("Recomposer control file conversion failed: ") + e.what());
        }
    }
    else
        throw std::runtime_error("Unknown RCP file type");
}

/// <summary>
/// Converts an RCP sequence.
/// </summary>
void converter_t::ConvertSequence(const std::vector<uint8_t> & rcpData, std::vector<uint8_t> & midData)
{
    rcp_t RCP(_Options);

    RCP._Version = GetFileType(rcpData);

    if (RCP._Version >= 0x10)
        throw std::runtime_error("Unknown RCP file type");

#ifdef _RCP_VERBOSE
    std::println("RCP version {}\n", RCP._Version);
#endif

    size_t Offset = 0;

    const uint8_t * RCPData = rcpData.data();

    if (RCP._Version == 2)
    {
        RCP._Title.Assign(&RCPData[Offset + 0x020], 0x40);

        RCP._CommentSize = 28;

        RCP._Comments.Assign(&RCPData[Offset + 0x060], 12 * 28); // 12 lines, 28 characters

        RCP._TicksPerQuarter     = (uint16_t) ((RCPData[Offset + 0x1E7] << 8) | RCPData[Offset + 0x1C0]); // Hi- and lo-byte.
        RCP._Tempo               = RCPData[Offset + 0x1C1]; // In bpm
        RCP._BPMNumerator        = RCPData[Offset + 0x1C2]; // Time signature numerator (in bpm)
        RCP._BPMDenominator      = RCPData[Offset + 0x1C3]; // Time signature denominator (in bpm)
        RCP._KeySignature        = RCPData[Offset + 0x1C4];
        RCP._GlobalTransposition = (int8_t) RCPData[Offset + 0x1C5];

        RCP._CM6FileName .AssignSpecial(&RCPData[Offset + 0x1C6], 0x10);
        RCP._GSD1FileName.AssignSpecial(&RCPData[Offset + 0x1D6], 0x10);

        RCP._TrackCount =  RCPData[Offset + 0x1E6];         // 0 (RCP v0), 18 (RCP v1) or 36 (RCP v2)

        Offset += 0x1E8 + 0x0E + 0x10;
        Offset += 32 * (14 + 2); // Skip rhythm definitions (16 bytes each)
    }
    else
    {
        RCP._Title.Assign(&RCPData[Offset + 0x020], 0x80);

        RCP._CommentSize = 30;

        RCP._Comments.Assign(&RCPData[Offset + 0x0A0], 12 * 30); // 12 lines, 30 characters

        RCP._TrackCount          = ReadLE16(&RCPData[Offset + 0x0208]);
        RCP._TicksPerQuarter     = ReadLE16(&RCPData[Offset + 0x020A]);
        RCP._Tempo               = ReadLE16(&RCPData[Offset + 0x020C]); // In bpm
        RCP._BPMNumerator        = RCPData[Offset + 0x020E];            // Time signature numerator (in bpm)
        RCP._BPMDenominator      = RCPData[Offset + 0x020F];            // Time signature denominator (in bpm)
        RCP._KeySignature        = RCPData[Offset + 0x0210];
        RCP._GlobalTransposition = (int8_t) RCPData[Offset + 0x0211];

        RCP._GSD1FileName.AssignSpecial(&RCPData[Offset + 0x298], 0x10);
        RCP._GSD2FileName.AssignSpecial(&RCPData[Offset + 0x2A8], 0x10);
        RCP._CM6FileName .AssignSpecial(&RCPData[Offset + 0x2B8], 0x10);

        Offset += 0x318;
        Offset += 128 * (14 + 2); // skip rhythm definitions (16 bytes each)
    }

    // Sanitize the values we read.
    if (RCP._TrackCount == 0)
        RCP._TrackCount = 18; // Early RCP files have the value set to 0 and alway assume 18 tracks.

    if (RCP._Tempo < 8 || RCP._Tempo > 250)
        RCP._Tempo = 120;

    if (RCP._KeySignature > 32)
        RCP._KeySignature = 0;

    if ((RCP._GlobalTransposition < -36) || (RCP._GlobalTransposition > 36))
        RCP._GlobalTransposition = 0;

    const uint32_t NameSize = 24;
    const uint32_t DataSize = 24;

    // Read the RCP tracks.
    std::vector<track_t> RCPTracks(RCP._TrackCount);

    {
        size_t TrackOffset = Offset + (8 * (NameSize + DataSize)); // Skip the User SysEx messages for now.
        uint16_t n = 0;

        for (auto & Track : RCPTracks)
        {
            if (TrackOffset >= rcpData.size())
            {
            #ifdef _RCP_VERBOSE
                std::println("{:04X}: Warning: Insufficient track data.", (int) TrackOffset);
            #endif

                RCP._TrackCount = n;
                RCPTracks.resize(n);
                break;
            }

            RCP.ParseTrack(rcpData.data(), rcpData.size(), TrackOffset, &Track);

            Track.LoopCount = (uint16_t) ((Track.LoopStartOffs != 0) ? _Options.RCPLoopExpansion : 0);
            TrackOffset += Track.Size;

            ++n;
        }
    }

    if (_Options.ExpandLoops)
        BalanceTrackTimes(RCPTracks, (uint32_t) (RCP._TicksPerQuarter / 4), 0xFF);

    uint8_t ControlTrackCount = 0; // Number of tracks that contain control sequences.

    cm6_t CM6;
    gsd_t GSD1;
    gsd_t GSD2;

    if (_Options.IncludeControlData)
    {
        std::filesystem::path FilePath(_FilePath);

        char FileNameA[260];

        // Roland MT-32 / Roland CM-64 (Combines the CM-32L and CM-32P)
        if (RCP._CM6FileName.Len > 0)
        {
            ::memcpy(FileNameA, RCP._CM6FileName.Data, RCP._CM6FileName.Len), FileNameA[RCP._CM6FileName.Len] = '\0';

           FilePath.replace_filename(FileNameA);

            try
            {
                std::vector<uint8_t> Data;

                ReadFile(FilePath.c_str(), Data);

                CM6.Initialize(Data);

                std::string Text(RCP._CM6FileName.Data, RCP._CM6FileName.Len);

                #ifdef _RCP_VERBOSE
                std::println("Using CM6 {} control file \"{}\".", ((CM6.DeviceType != 0) ? "CM-64" : "MT-32"), Text);
                #endif
                ControlTrackCount++;
            }
            catch (std::exception & e)
            {
                throw std::runtime_error(std::format("Failed to load CM6 control file \"{}\": {}", FileNameA, e.what()));
            }
        }

        // Roland SC-55
        if (RCP._GSD1FileName.Len > 0)
        {
            ::memcpy(FileNameA, RCP._GSD1FileName.Data, RCP._GSD1FileName.Len), FileNameA[RCP._GSD1FileName.Len] = '\0';

            FilePath.replace_filename(FileNameA);

            try
            {
                std::vector<uint8_t> Data;

                ReadFile(FilePath.c_str(), Data);

                GSD1.Initialize(Data);

                const std::string FileName(RCP._GSD1FileName.Data, RCP._GSD1FileName.Len);

                #ifdef _RCP_VERBOSE
                std::println("Using GSD control file \"{}\".", FileName);
                #endif
                ControlTrackCount++;
            }
            catch (std::exception & e)
            {
                throw std::runtime_error(std::format("Failed to load GSD control file \"{}\": {}", FileNameA, e.what()));
            }
        }

        // Roland SC-55
        if (RCP._GSD2FileName.Len > 0)
        {
            ::memcpy(FileNameA, RCP._GSD2FileName.Data, RCP._GSD2FileName.Len), FileNameA[RCP._GSD2FileName.Len] = '\0';

            FilePath.replace_filename(FileNameA);

            try
            {
                std::vector<uint8_t> Data;

                ReadFile(FilePath.c_str(), Data);

                GSD2.Initialize(Data);

                const std::string FileName(RCP._GSD2FileName.Data, RCP._GSD2FileName.Len);

                #ifdef _RCP_VERBOSE
                std::println("Using GSD control file \"{}\" for port B.", FileName);
                #endif
                ControlTrackCount++;
            }
            catch (std::exception & e)
            {
                throw std::runtime_error(std::format("Failed to load GSD control file \"{}\": {}", FileNameA, e.what()));
            }
        }
    }

    #ifdef _RCP_VERBOSE
    std::println("Converting...");
    #endif

    midi_stream_t MIDIStream(0x20000);

    // Write the MIDI header.
    MIDIStream.WriteMIDIHeader(1, (uint16_t) (1 + ControlTrackCount + RCP._TrackCount), RCP._TicksPerQuarter);

    uint8_t Temp[32];

    // Write the conductor track.
    {
        std::println("Creating conductor track...");

        MIDIStream._TickCount = 0;

        MIDIStream.BeginWriteMIDITrack();

        if (RCP._Title.Len > 0)
            MIDIStream.WriteMetaEvent(midi::TrackName, RCP._Title.Data, RCP._Title.Len);

        // Comments
        if (RCP._Comments.Len > 0)
        {
            // The comments section consists of 12 lines with 28 or 30 characters each.
            for (uint16_t i = 0; i < RCP._Comments.Len; i += RCP._CommentSize)
            {
                const char * Text = &RCP._Comments.Data[i];

                uint32_t Size = GetTrimmedLength(Text, RCP._CommentSize, ' ', false);

                if (Size == 0)
                    Size = 1; // Some sequencers remove empty events, so keep at least 1 space.

                MIDIStream.WriteMetaEvent(midi::Text, Text, Size);
            }
        }

        {
            const uint32_t Tempo = BPM2Ticks(RCP._Tempo, 64);

            MIDIStream.SetTempo(Tempo);
            MIDIStream.WriteMetaEvent(midi::SetTempo, Tempo, 3);

            #ifdef _RCP_VERBOSE
            std::println("Tempo: {} bpm, {} ticks.", RCP._Tempo, Tempo);
            #endif
        }

        if (RCP._BPMNumerator > 0) // time signature being 0/0 happened in AB_AFT32.RCP
        {
            RCP2MIDITimeSignature(RCP._BPMNumerator, RCP._BPMDenominator, Temp);

            MIDIStream.WriteMetaEvent(midi::TimeSignature, Temp, 4);

            #ifdef _RCP_VERBOSE
            std::println("Time signature: {}/{}.", RCP._BPMNumerator, RCP._BPMDenominator);
            #endif
        }

        {
            RCP2MIDIKeySignature(RCP._KeySignature, Temp);

            MIDIStream.WriteMetaEvent(midi::KeySignature, Temp, 2);

            #ifdef _RCP_VERBOSE
            std::println("Key signature: {}.", RCP._KeySignature);
            #endif
        }

        MIDIStream.WriteEvent(midi::MetaData, midi::EndOfTrack, 0);

        MIDIStream.EndWriteMIDITrack();
    }

    uint32_t RunningTime = 0;

    if (ControlTrackCount > 0)
    {
        if (RCP._CM6FileName.Len > 0)
        {
            MIDIStream._TickCount = 0;

            MIDIStream.BeginWriteMIDITrack();

            MIDIStream.WriteMetaEvent(midi::TrackName, RCP._CM6FileName.Data, RCP._CM6FileName.Len);

            MIDIStream.WriteRolandSysEx(SysExHeaderMT32, 0x7F0000, nullptr, 0, 0); // MT-32 Reset

            // Add a delay of ~400 ms.
            {
                const auto MulDivRound = [](uint32_t val, uint32_t mul, uint32_t div) -> uint32_t
                {
                    return (uint32_t) (((uint64_t) val * mul + div / 2) / div);
                };

                const uint32_t Delay = MulDivRound(400, MIDIStream.GetTicksPerQuarter() * 1000, MIDIStream.GetTempo()); // (N ms / 1,000 ms) / (tempoInTicks / 1,000,000)

                const uint32_t Timestamp = MIDIStream.GetDuration() + Delay;

                MIDIStream.SetDuration(Timestamp);
            }

            Convert(CM6, MIDIStream, 0x11);

            RunningTime += MIDIStream._TickCount;

            MIDIStream.WriteEvent(midi::MetaData, midi::EndOfTrack, 0);

            MIDIStream.EndWriteMIDITrack();
        }

        // A Recomposer G36 file can reference two GSD files, one for each MIDI port. (Port A)
        if (RCP._GSD1FileName.Len > 0)
        {
            MIDIStream._TickCount = 0;

            MIDIStream.BeginWriteMIDITrack();

            MIDIStream.WriteMetaEvent(midi::TrackName, RCP._GSD1FileName.Data, RCP._GSD1FileName.Len);

            if (RCP._GSD2FileName.Len > 0)
            {
                Temp[0] = 0x00; // Port A
                MIDIStream.WriteMetaEvent(midi::MIDIPort, Temp, 1);
            }

            Convert(GSD1, MIDIStream, 0x11);

            RunningTime += MIDIStream._TickCount;

            MIDIStream.WriteEvent(midi::MetaData, midi::EndOfTrack, 0);

            MIDIStream.EndWriteMIDITrack();
        }

        // A Recomposer G36 file can reference two GSD files, one for each MIDI port. (Port B)
        if (RCP._GSD2FileName.Len > 0)
        {
            MIDIStream._TickCount = 0;

            MIDIStream.BeginWriteMIDITrack();

            MIDIStream.WriteMetaEvent(midi::TrackName, RCP._GSD2FileName.Data, RCP._GSD2FileName.Len);

            Temp[0] = 0x01; // Port B
            MIDIStream.WriteMetaEvent(midi::MIDIPort, Temp, 1);

            Convert(GSD2, MIDIStream, 0x11);

            RunningTime += MIDIStream._TickCount;

            MIDIStream.WriteEvent(midi::MetaData, midi::EndOfTrack, 0);

            MIDIStream.EndWriteMIDITrack();
        }
    }

    // Read the User SysEx messages.
    {
        for (auto & SysEx : RCP._SysEx)
        {
            const size_t SyxOffset = Offset;

            SysEx.Name.Assign(RCPData + Offset, NameSize);

            Offset += NameSize;

            SysEx.Data = RCPData + Offset; // // Without leading 0xF0, padded with 0xF7
            SysEx.Size = GetTrimmedLength((const char *) SysEx.Data, DataSize, (char) (std::byte) 0xF7, true);

            Offset += DataSize;

        #ifdef _RCP_VERBOSE
            std::println("{:04X}: User SysEx \"{}\",", (int) SyxOffset, msc::TextToUTF8(SysEx.Name.Data, SysEx.Name.Len));

            if (SysEx.Size != 0)
            {
                for (size_t i = 0; i < SysEx.Size; ++i)
                    std::println(" {:02X}", SysEx.Data[i]);

                std::println();
            }
            else
                std::println(" Empty");
        #endif
        }
    }

    if (RunningTime > 0)
    {
        uint32_t TicksPerBar;

        if (RCP._BPMNumerator == 0 || RCP._BPMDenominator == 0)
            TicksPerBar = MIDIStream.GetTicksPerQuarter() * 4; // Assume 4/4 time signature.
        else
            TicksPerBar = RCP._BPMNumerator * (MIDIStream.GetTicksPerQuarter() * 4) / RCP._BPMDenominator;

        // Round the initial timestamp up to a full bar.
        RunningTime = (RunningTime + TicksPerBar - 1) / TicksPerBar * TicksPerBar;

    #ifdef _RCP_VERBOSE
        std::println("Initial timestamp: {} ticks ({} bars)", RunningTime, RunningTime / TicksPerBar);
    #endif
    }
    #ifdef _RCP_VERBOSE
    else
        std::println("Initial timestamp: {} ticks", RunningTime);
    #endif

    for (auto & RCPTrack : RCPTracks)
    {
        MIDIStream._TickCount = 0;

        MIDIStream.BeginWriteMIDITrack();

        MIDIStream.SetDuration(RunningTime);

        try
        {
            RCP.ConvertTrack(rcpData.data(), rcpData.size(), Offset, &RCPTrack, MIDIStream);
        }
        catch (std::exception &)
        {
        // Assume that early EOF is not an error.
        #ifdef _RCP_VERBOSE
            std::println("Warning: Early end-of-track.");
        #endif
        }

        MIDIStream.WriteEvent(midi::MetaData, midi::EndOfTrack, 0);

        MIDIStream.EndWriteMIDITrack();
    }

    midData.assign(MIDIStream.GetData(), MIDIStream.GetData() + MIDIStream.GetOffs());

    MIDIStream.Reset();
    MIDIStream.WriteMIDIHeader(1, (uint16_t) (1 + ControlTrackCount + RCP._TrackCount), RCP._TicksPerQuarter);

    std::println("Done.");
}

/// <summary>
/// Converts an RCP control file.
/// </summary>
void converter_t::ConvertControl(const std::vector<uint8_t> & ctrlData, std::vector<uint8_t> & midiData, uint8_t fileType, uint8_t outMode)
{
    cm6_t CM6File;
    gsd_t GSDFile;

    if (fileType == 0x10)
    {
        CM6File.Initialize(ctrlData);

    #ifdef _RCP_VERBOSE
        std::println("CM6 control file, {} mode.", (CM6File.DeviceType != 0) ? "CM-64" : "MT-32");
    #endif
    }
    else
    if (fileType == 0x11)
    {
        GSDFile.Initialize(ctrlData);

    #ifdef _RCP_VERBOSE
        std::println("GSD control file");
    #endif
    }
    else
        throw std::runtime_error("Unknown file type");

    midi_stream_t MIDIStream(0x10000);

    if (outMode & 0x01) // MIDI mode
    {
        MIDIStream._TickCount = 0;

        MIDIStream.WriteMIDIHeader(1, 1, 48);

        MIDIStream.BeginWriteMIDITrack();

        if (fileType == 0x10)
            Convert(CM6File, MIDIStream, outMode);
        else
            Convert(GSDFile, MIDIStream, outMode);

        MIDIStream.WriteEvent(midi::MetaData, midi::EndOfTrack, 0);

        MIDIStream.EndWriteMIDITrack();
    }
    else
    {
        if (fileType == 0x10)
            Convert(CM6File, MIDIStream, outMode);
        else
            Convert(GSDFile, MIDIStream, outMode);
    }

    midiData.assign(MIDIStream.GetData(), MIDIStream.GetData() + MIDIStream.GetOffs());
}

/// <summary>
/// Converts a GSD file to a MIDI stream.
/// </summary>
void converter_t::Convert(const gsd_t & gsdFile, midi_stream_t & midiStream, uint8_t mode)
{
    static const uint8_t Part2Channel[16] = { 0x09, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F };
    static const uint8_t Channel2Part[16] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x00, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F };

    // The order follows how Recomposer 3.0 sends the data.
    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "SC-55 Common Settings");

    // Recomposer 3.0 sends Master Volume (40 00 04), Key-Shift (40 00 06) and Pan (via GM SysEx) separately, but doing a bulk-dump works just fine on SC-55/88.
    midiStream.WriteRolandSysEx(SysExHeaderSC55, 0x400000, gsdFile.System, 0x07, SYXOPT_DELAY);

    {
        uint8_t VoiceReserve[0x10] = { };

        for (size_t i = 0; i < _countof(VoiceReserve); ++i)
            VoiceReserve[i] = gsdFile.PartParams[Part2Channel[i] * 0x7A + 0x79];

        if (mode & 0x10)
            midiStream.WriteMetaEvent(midi::MetaDataType::Text, "SC-55 Voice Reserve");

        midiStream.WriteRolandSysEx(SysExHeaderSC55, 0x400110, VoiceReserve, _countof(VoiceReserve), SYXOPT_DELAY);
    }

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "SC-55 Reverb Settings");

    midiStream.WriteRolandSysEx(SysExHeaderSC55, 0x400130, gsdFile.ReverbParams, 0x07, SYXOPT_DELAY);

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "SC-55 Chorus Settings");

    midiStream.WriteRolandSysEx(SysExHeaderSC55, 0x400138, gsdFile.ChorusParams, 0x08, SYXOPT_DELAY);

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "SC-55 Part Settings");

    {
        uint8_t Bulk[0x100] = { };

        for (uint8_t i = 0; i < 16; ++i) // Each channel
        {
            uint32_t AddrOffs  = (uint32_t) (0x90 + (Channel2Part[i] * 0xE0));
            uint32_t SysExAddr = ((AddrOffs & 0x007F) << 0) | ((AddrOffs & 0x3F80) << 1);

            ConvertParameter2Bulk(&gsdFile.PartParams[i * 0x7A], Bulk);

            midiStream.WriteRolandSysEx(SysExHeaderSC55, 0x480000 | SysExAddr, Bulk, 0xE0, SYXOPT_DELAY, 0x80);
        }

        if (mode & 0x10)
            midiStream.WriteMetaEvent(midi::MetaDataType::Text, "SC-55 Drum Setup");

        for (size_t i = 0; i < 2; ++i) // Each drum map
        {
            // Drum level, pan, reverb, chorus
            static const uint8_t DRMPAR_ADDR[4] = { 0x02, 0x06, 0x08, 0x0A };

            const uint8_t * DrumMap = &gsdFile.DrumSetup[i * 0x014C];

            uint8_t Parameter[0x80];

            for (size_t j = 0; j < 4; ++j)
            {
                uint32_t SysExAddr = (uint32_t) (i << 12) | (DRMPAR_ADDR[j] << 8);

                ::memset(Parameter, 0, sizeof(Parameter));

                for (size_t k = 0; k < 82; k++) // Each MIDI note, 27 through 108
                    Parameter[27 + k] = DrumMap[j + (k * 4)]; // 4 bytes: Drum Level, Pan, Reverb send/switch, Chorus send/switch

                ConvertBytes2Nibbles(Parameter, sizeof(Parameter), Bulk);

                midiStream.WriteRolandSysEx(SysExHeaderSC55, 0x490000 | SysExAddr, Bulk, sizeof(Bulk), SYXOPT_DELAY, 0x80);
            }
        }
    }

    // Recomposer 3.0 doesn't seem to send SysEx for the additional Master Tuning settings.

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "Setup Finished.");
}

/// <summary>
/// Converts a CM6 file to a MIDI file.
/// </summary>
void converter_t::Convert(const cm6_t & cm6File, midi_stream_t & midiStream, uint8_t mode)
{
    if (mode & 0x01)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, cm6File.Comment.Data, cm6File.Comment.Len);

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "MT-32 System");

    midiStream.WriteRolandSysEx(SysExHeaderMT32, 0x100000, cm6File.CM32LSystem, 0x17, SYXOPT_DELAY);

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "MT-32 Patch Temporary");

    midiStream.WriteRolandSysEx(SysExHeaderMT32, 0x030000, cm6File.CM32LTempPatches, 0x90, SYXOPT_DELAY);

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "MT-32 Rhythm Setup");

    midiStream.WriteRolandSysEx(SysExHeaderMT32, 0x030110, cm6File.CM32LTempRhythm, 0x154, SYXOPT_DELAY, 0x100);

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "MT-32 Timbre Temporary");

    midiStream.WriteRolandSysEx(SysExHeaderMT32, 0x040000, cm6File.CM32LTempTimbres, 0x7B0, SYXOPT_DELAY, 0x100);

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "MT-32 Patch Memory");

    midiStream.WriteRolandSysEx(SysExHeaderMT32, 0x050000, cm6File.CM32LPatchMemory, 0x400, SYXOPT_DELAY, 0x100);

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "MT-32 Timbre Memory");

    midiStream.WriteRolandSysEx(SysExHeaderMT32, 0x080000, cm6File.CM32LTimbreMemory, 0x4000, SYXOPT_DELAY, 0x100);

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "CM-32P Patch Temporary");

    midiStream.WriteRolandSysEx(SysExHeaderMT32, 0x500000, cm6File.CM32PTempPatches, 0x7E, SYXOPT_DELAY);

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "CM-32P Patch Memory");

    midiStream.WriteRolandSysEx(SysExHeaderMT32, 0x510000, cm6File.CM32PPatchMemory, 0x980, SYXOPT_DELAY, 0x100);

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "CM-32P System");

    midiStream.WriteRolandSysEx(SysExHeaderMT32, 0x520000, cm6File.CM32PSystem, 0x11, SYXOPT_DELAY);

    if (mode & 0x10)
        midiStream.WriteMetaEvent(midi::MetaDataType::Text, "Setup Finished.");
}

/// <summary>
/// Adjusts the value of trkInf->loopTimes so that all tracks play for the approximately same time.
/// When a track's loop has less ticks than minLoopTicks, then it is ignored.
/// Returns the number of adjusted tracks.
/// </summary>
uint16_t converter_t::BalanceTrackTimes(std::vector<track_t> & tracks, uint32_t minLoopTicks, uint8_t verbose)
{
    uint32_t MaxTicks = 0;

    for (auto & Track : tracks)
    {
        uint32_t Duration = 0;

        if (Track.LoopCount != 0)
        {
            uint32_t LoopTicks = (Track.Duration - Track.LoopStartTick);

            Duration = Track.Duration + LoopTicks * (Track.LoopCount - 1);
        }
        else
            Duration = Track.Duration;

        if (MaxTicks < Duration)
            MaxTicks = Duration;
    }

    uint16_t AdjustCount = 0;

    uint32_t i = 0;

    for (auto & RCPTrack : tracks)
    {
        uint32_t Duration = 0;

        uint32_t LoopTicks = (RCPTrack.LoopCount != 0) ? (RCPTrack.Duration - RCPTrack.LoopStartTick) : 0;

        // Ignore tracks with very short loops.
        if (LoopTicks < minLoopTicks)
        {
            #ifdef _RCP_VERBOSE
            if (LoopTicks > 0 && (verbose & 0x02))
                std::println("Track {}: Ignoring micro-loop ({} ticks).", i, LoopTicks);
            #endif
            continue;
        }

        // Heuristic: The track needs additional loops, if the longest track is longer than the current track + 1/4 loop.
        Duration = RCPTrack.Duration + LoopTicks * (RCPTrack.LoopCount - 1);

        if (Duration + LoopTicks / 4 < MaxTicks)
        {
            Duration = MaxTicks - RCPTrack.LoopStartTick; // desired length of the loop

            RCPTrack.LoopCount = (uint16_t)((Duration + LoopTicks / 3) / LoopTicks);

            AdjustCount++;

            #ifdef _RCP_VERBOSE
            if (verbose & 0x01)
                std::println("Track {}: Extended loop to {} times.", i, RCPTrack.LoopCount);
            #endif
        }

        ++i;
    }

    return AdjustCount;
}

/// <summary>
/// Gets the file type of the data.
/// </summary>
uint8_t converter_t::GetFileType(const std::vector<uint8_t> & rcpData) noexcept
{
    const char * Magic = (const char *) rcpData.data();

    if (rcpData.size() < 0x20)
        return 0xFE; // Incomplete

    if (::strcmp(Magic, "RCM-PC98V2.0(C)COME ON MUSIC\r\n") == 0)
        return 0x02;
    else
    if (:: strcmp(Magic, "COME ON MUSIC RECOMPOSER RCP3.0") == 0)
        return 0x03;

    if (::strcmp(Magic, "COME ON MUSIC") == 0)
    {
        if (::memcmp(&Magic[0x0E], "\0\0R ", 0x04) == 0)
            return 0x10; // CM6 file
        else
        if (:: strcmp(&Magic[0x0E], "GS CONTROL 1.0") == 0)
            return 0x11; // GSD file
    }

    return 0xFF; // Unknown
}

/// <summary>
/// Parses the RCP track data.
/// </summary>
void rcp_t::ParseTrack(const uint8_t * data, size_t size, size_t offset, track_t * track) const
{
    if (offset >= size)
        throw std::runtime_error("Insufficient data to read track");

#ifdef _RCP_VERBOSE
    std::println("{:04X}: Track begin", (int) offset);
#endif

    const size_t TrackHead = offset;

    uint32_t TrackSize = 0;

    if (_Version == 2)
    {
        TrackSize = ReadLE16(data + offset);
        offset += 2;
    }
    else
    if (_Version == 3)
    {
        TrackSize = ReadLE32(data + offset);
        offset += 4;
    }

    const size_t TrackTail = std::min(TrackHead + TrackSize, (size_t) size);

    // Process the RCP track header.
    if (offset + 0x2A > size)
        throw std::runtime_error("Insufficient data to read track header");

    offset += 0x2A; // Skip the track header.

    track->Offset        = TrackHead;
    track->Size          = TrackSize;
    track->Duration      = 0;
    track->LoopStartOffs = 0;
    track->LoopStartTick = 0;

    std::vector<size_t> MeasureOffsets;

    MeasureOffsets.reserve(256);
    MeasureOffsets.push_back(offset); // Measure 0 is always the start of the track.

    bool StopTrackProcessing = false;

    size_t ParentOffset = 0;

    std::array<loop_t, 8> Loops = { };

    size_t LoopIndex = 0;

    while ((offset < TrackTail) && !StopTrackProcessing)
    {
        uint8_t  CmdType     = 0;
        uint16_t CmdP0       = 0;
        uint8_t  CmdP1       = 0;
        uint8_t  CmdP2       = 0;
        uint16_t CmdDuration = 0;

        if (_Version == 2)
        {
            CmdType     = data[offset + 0x00];
            CmdP0       = data[offset + 0x01];
            CmdP1       = data[offset + 0x02];
            CmdP2       = data[offset + 0x03];
            CmdDuration = CmdP1;

            offset += 4;
        }
        else
        if (_Version == 3)
        {
            CmdType     = data[offset + 0x00];
            CmdP2       = data[offset + 0x01];
            CmdP0       = ReadLE16(&data[offset + 0x02]);
            CmdP1       = data[offset + 0x04];
            CmdDuration = ReadLE16(&data[offset + 0x04]);

            offset += 6;
        }

        switch (CmdType)
        {
            case 0xF8: // Loop End
            {
                if (LoopIndex != 0)
                {
                    Loops[--LoopIndex].Count++;

                    if ((CmdP0 == 0) || (CmdP0 >= 0x7F))
                    {
                        track->LoopStartOffs = Loops[LoopIndex].StartOffset;
                        track->LoopStartTick = Loops[LoopIndex].StartTick;

                        StopTrackProcessing = true;
                    }
                    else
                    {
                        if (Loops[LoopIndex].Count < CmdP0)
                        {
                            ParentOffset = Loops[LoopIndex].ParentOffset;
                            offset       = Loops[LoopIndex].StartOffset;

                            ++LoopIndex;
                        }
                    }
                }

                CmdP0 = 0;
                break;
            }

            case 0xF9: // Loop Begin
            {
                if (LoopIndex < 8)
                {
                    Loops[LoopIndex].ParentOffset = ParentOffset;
                    Loops[LoopIndex].StartOffset  = offset;
                    Loops[LoopIndex].StartTick    = track->Duration;
                    Loops[LoopIndex].Count        = 0;

                    ++LoopIndex;
                }

                CmdP0 = 0;
                break;
            }

            case 0xFC: // Repeat previous bar
            {
                if (ParentOffset == 0)
                {
                    offset -= (_Version == 2) ? 0x04 : 0x06;

                    do
                    {
                        size_t OldOffset = offset;

                        uint16_t MeasureIndex = 0;
                        uint32_t MeasureOffset = 0;

                        if (_Version == 2)
                        {
                            CmdP0 = data[offset + 0x01];
                            CmdP1 = data[offset + 0x02];
                            CmdP2 = data[offset + 0x03];

                            MeasureIndex  = (uint16_t)  (CmdP0          | ((CmdP1 & 0x03) << 8));
                            MeasureOffset = (uint32_t) ((CmdP1 & ~0x03) |  (CmdP2         << 8));

                            offset += 0x04;
                        }
                        else
                        {
                            MeasureIndex  = ReadLE16(&data[offset + 0x02]);
                            MeasureOffset = (uint32_t) (0x002E + (ReadLE16(&data[offset + 0x04]) - 0x0030) * 6);

                            offset += 0x06;
                        }

                        if (MeasureIndex >= MeasureOffsets.size())
                            break;

                        if (TrackHead + MeasureOffset == OldOffset)
                            break; // Prevent recursion

                        if (ParentOffset == 0) // Necessary for following FC command chain
                            ParentOffset = offset;

                        offset = TrackHead + MeasureOffset;
                    }
                    while (data[offset] == 0xFC);
                }
                else
                {
                    offset = ParentOffset;

                    ParentOffset = 0;
                }

                CmdP0 = 0;
                break;
            }

            case 0xFD: // End of Measure
            {
                if (ParentOffset == 0)
                {
                    if (MeasureOffsets.size() >= 0x8000)
                    {
                    #ifdef _RCP_VERBOSE
                        std::println("Warning: too many measures in track.");
                    #endif

                        StopTrackProcessing = true;
                        break;
                    }

                    // Remember the start of the next measure.
                    MeasureOffsets.push_back(offset);
                }
                else
                {
                    // Return from the repeated measure to the command following the 0xFC origin.
                    offset = ParentOffset;

                    ParentOffset = 0;
                }

                if (_Options.WolfteamLoopMode && (MeasureOffsets.size() == 2))
                {
                    LoopIndex = 0;

                    Loops[LoopIndex].ParentOffset = ParentOffset;
                    Loops[LoopIndex].StartOffset  = offset;
                    Loops[LoopIndex].StartTick    = track->Duration;
                    Loops[LoopIndex].Count        = 0;

                    ++LoopIndex;
                }

                CmdP0 = 0;
                break;
            }

            case 0xFE: // Track end
            {
                StopTrackProcessing = true;

                if (_Options.WolfteamLoopMode && (LoopIndex > 0))
                {
                    LoopIndex = 0;

                    track->LoopStartOffs = Loops[LoopIndex].StartOffset;
                    track->LoopStartTick = Loops[LoopIndex].StartTick;
                }

                CmdP0 = 0;
                break;
            }

            default:
            {
                if (CmdType >= 0xF0)
                    CmdP0 = 0;
            }
        }

        track->Duration += CmdP0;
    }

#ifdef _RCP_VERBOSE
    std::println("{:04X}: Track End: {} measures, {} ticks.\n", (int) offset, (int) MeasureOffsets.size(), track->Duration);
#endif
}

/// <summary>
/// Converts an RCP track to a MIDI track.
/// </summary>
void rcp_t::ConvertTrack(const uint8_t * data, size_t size, size_t & offset, track_t * track, midi_stream_t & midiStream) const
{
    size_t Offset = offset;

    if (Offset >= size)
        throw std::runtime_error("Invalid start of track position");

    const size_t TrackHead = Offset;

    uint32_t TrackSize = 0;

    if (_Version == 2)
    {
        TrackSize = ReadLE16(&data[Offset]);

        // Bits 0/1 are used as 16/17, allowing for up to 256 KB per track. This is used by some ItoR.x conversions.
        TrackSize = (TrackSize & ~0x03) | ((TrackSize & 0x03) << 16);
        Offset += 2;
    }
    else
    {
        TrackSize = ReadLE32(&data[Offset]);
        Offset += 4;
    }

    const size_t TrackTail = std::min(TrackHead + TrackSize, (size_t) size);

    if (Offset + 0x2A > size)
        throw std::runtime_error("Insufficient data to read track header");

    uint8_t TrackId    = data[Offset + 0x00]; // Track ID (1-based)
    uint8_t RhythmMode = data[Offset + 0x01]; // Rhythm mode (0x00 - off, 0x80 - on, others undefined / fall back to off)
    uint8_t SrcChannel = data[Offset + 0x02]; // MIDI channel (0xFF = null device (Don't play), 0x00..0x0F = port A ch 0..15, 0x10..0x1F = port B ch 0..15)

    uint8_t DstChannel = 0x00;

    if (SrcChannel & 0x80)
    {
        // When the KeepMutedChannels option is off, prevent events from being written to the MIDI file by setting DstChannel to 0xFF.
        DstChannel = _Options.KeepMutedChannels ? (uint8_t) 0x00 : (uint8_t) 0xFF;
        SrcChannel = 0x00;
    }
    else
    {
        DstChannel = (uint8_t) (SrcChannel >> 4);
        SrcChannel &= 0x0F;
    }

    int8_t Transposition = (int8_t) data[Offset + 0x03]; // Key Offset
    int32_t StartTick    = (int32_t) (int8_t) data[Offset + 0x04];
    uint8_t MuteMode    = data[Offset + 0x05];

    string_t TrackName;

    TrackName.Assign(&data[Offset + 0x06], 0x24);

    Offset += 0x2A; // Skip the track header.

    {
        const std::string Text(TrackName.Data, TrackName.Len);

    #ifdef _RCP_VERBOSE
        std::println("Track {:02X}, \"{}\"", TrackId, Text);

        std::println("    Rhythm Mode: {:02X}, Src Channel: {:02X}, Dst Channel: {:02X}, Transposition: {:4}, Start Tick: {:6}, Mute Mode: {:02X}", RhythmMode, SrcChannel, DstChannel, Transposition, StartTick, MuteMode);

        // For MuteMode, 0x00 == off, 0x01 == on. Others are undefined.
        if ((MuteMode != 0x00) && (MuteMode != 0x01))
            std::println("Warning: Track {:2}: Unknown Mute Mode 0x{:02X}.", TrackId, MuteMode);

        // For RhythmMode, values 0 (melody channel) and 0x80 (rhythm channel) are common. Some songs use different values, but the actual meaning of the value is unknown.
        if ((RhythmMode != 0) && (RhythmMode != 0x80))
            std::println("Warning: Track {:2}: Unknown Rhythm Mode 0x{:02X}.", TrackId, RhythmMode);
    #endif
    }

    // Write the track setup.
    {
        const uint32_t OldDuration = midiStream.GetDuration();

        midiStream.SetDuration(0); // Make sure all events have timestamp 0.

        if (TrackName.Len > 0)
            midiStream.WriteMetaEvent(midi::TrackName, TrackName.Data, TrackName.Len);

        if ((MuteMode == 0x01) && !_Options.KeepMutedChannels)
        {
            // Ignore muted tracks.
            offset = TrackHead + TrackSize;

            return;
        }

        if (DstChannel != 0xFF)
        {
            midiStream.WriteMetaEvent(midi::MIDIPort,      &DstChannel, 1);
            midiStream.WriteMetaEvent(midi::ChannelPrefix, &SrcChannel, 1);
        }

        // Transposition in semitones, 7-bit signed: 0 = no transposition, 0x0C = +1 octave, 0x74 = -1 octave, added together with global transposition, 0x80..0xFF = rhythm track (no per-track transposition, ignores global transposition as well).
        if (Transposition & 0x80)
        {
            Transposition = 0; //Ignore the transposition for rhythm channels.
        }
        else
        {
            Transposition = (Transposition & 0x40) ? (-0x80 + Transposition) : Transposition; // 7-bit -> 8-bit sign extension
            Transposition += _GlobalTransposition;
        }

        midiStream.SetDuration(OldDuration);

        midiStream.RunningNotes.Reset();
    }

    midiStream.SetChannel(SrcChannel);

    // Add "StartTick" offset to the initial timestamp.
    {
        uint32_t Timestamp = midiStream.GetDuration();

        if ((StartTick >= 0) || (-StartTick <= (int32_t) Timestamp))
        {
            Timestamp += StartTick;
            StartTick = 0;
        }
        else
        {
            StartTick += Timestamp;
            Timestamp = 0;
        }

        midiStream.SetDuration(Timestamp);
    }

    {
        std::vector<uint8_t> Buffer;

        uint8_t Temp[256];

        uint8_t GSParameters[6] = { }; // 0 device ID, 1 model ID, 2 address high, 3 address low
        uint8_t XGParameters[6] = { }; // 0 device ID, 1 model ID, 2 address high, 3 address low

        std::vector<size_t> MeasureOffsets;

        MeasureOffsets.reserve(256);
        MeasureOffsets.push_back(Offset);

        bool StopTrackProcessing = false;

        size_t ParentOffset = 0;
        uint16_t RepeatMeasureIndex = 0xFFFF;

        std::array<loop_t, 8> Loops = { };

        size_t LoopIndex = 0;
    
        while ((Offset < TrackTail) && !StopTrackProcessing)
        {
            size_t CmdOffset = Offset; // Offset of the start of the command

            uint8_t  CmdType     = 0;
            uint16_t CmdP0       = 0;
            uint8_t  CmdP1       = 0;
            uint8_t  CmdP2       = 0;
            uint16_t CmdDuration = 0;

            if (_Version == 2)
            {
                CmdType     = data[Offset + 0x00];
                CmdP0       = data[Offset + 0x01];
                CmdP1       = data[Offset + 0x02];
                CmdP2       = data[Offset + 0x03];
                CmdDuration = CmdP1;

                Offset += 4;
            }
            else
            if (_Version == 3)
            {
                CmdType     = data[Offset + 0x00];
                CmdP2       = data[Offset + 0x01];
                CmdP0       = ReadLE16(&data[Offset + 0x02]);
                CmdP1       = data[Offset + 0x04];
                CmdDuration = ReadLE16(&data[Offset + 0x04]);

                Offset += 6;
            }

            if (CmdType < 0x80)
            {
                // It's a note.
                const uint8_t Code = (uint8_t) ((CmdType + Transposition) & 0x7F);

                uint32_t Duration = midiStream.GetDuration();

                midiStream.RunningNotes.Update(midiStream, Duration);

                midiStream.SetDuration(Duration);

                for (size_t i = 0; i < midiStream.RunningNotes._Count; ++i)
                {
                    if (midiStream.RunningNotes._Notes[i].Code == Code)
                    {
                        // The note is already playing. Increase its duration.
                        midiStream.RunningNotes._Notes[i].Duration = midiStream.GetDuration() + CmdDuration;

                        CmdDuration = 0; // Prevents the note from being added to the MIDI stream again.
                        break;
                    }
                }

                // Should we add the note to the stream?
                if ((CmdDuration > 0) && (DstChannel != 0xFF))
                {
                #ifdef _RCP_VERBOSE
                    std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Note On {:02X} {:02X}", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, Duration, Code, CmdP2);
                #endif

                    midiStream.WriteEvent(midi::NoteOn, Code, CmdP2);

                    midiStream.RunningNotes.Add(midiStream.GetChannel(), Code, 0x80, CmdDuration);
                }
            }
            else
            {
                // It's a command.
                switch (CmdType)
                {
                    case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: // send User SysEx (defined via header)
                    {
                        if (DstChannel == 0xFF)
                            break;

                        const sysex_t & us = _SysEx[CmdType & 0x07];

                        uint16_t Size = ConvertRCPSysExToMIDISysEx(us.Data, (uint16_t) us.Size, Temp, CmdP1, CmdP2, SrcChannel);

                        // Append 0xF7 byte. It may be omitted with 24-byte User SysExes.
                        if ((Size > 0) && Temp[Size - 1] != 0xF7)
                            Temp[Size++] = 0xF7;

                        #ifdef _RCP_VERBOSE
                        {
                            std::string Text(us.Name.Data, us.Name.Len);

                            std::print("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Add User SysEx \"{}\",", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), Text);

                            for (uint16_t i = 0; i < Size; ++i)
                                std::print(" {:02X}", Temp[i]);

                            std::println();
                        }
                        #endif

                        if ((us.Name.Len > 0) && _Options.WriteSysExNames)
                            midiStream.WriteMetaEvent(midi::Text, us.Name.Data, us.Name.Len);

                        if (Size > 1)
                            midiStream.WriteEvent(midi::SysEx, Temp, Size);
                        #ifdef _RCP_VERBOSE
                        else
                            std::println("Warning: Track {:2}, 0x{:04X}: Using empty User SysEx command {}.", TrackId, (int) CmdOffset, CmdType & 0x07);
                        #endif
                        break;
                    }

                    case 0x98: // Add SysEx message.
                    {
                        uint16_t Size = GetCommandListSize(data, size, Offset, MCMD_INI_EXCLUDE | MCMD_RET_DATASIZE);

                        if (Buffer.size() < Size)
                            Buffer.resize((size_t) ((Size + 0x0F) & ~0x0F)); // Round up to 0x10.

                        Size = GetCommandList(data, size, Offset, Buffer.data(), Buffer.size(), MCMD_INI_EXCLUDE);

                        if (DstChannel == 0xFF)
                            break;

                        Size = ConvertRCPSysExToMIDISysEx(Buffer.data(), Size, Buffer.data(), CmdP1, CmdP2, SrcChannel);

                        #ifdef _RCP_VERBOSE
                        {
                            std::print("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Send SysEx,", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration());

                            for (uint16_t i = 0; i < Size; ++i)
                                std::print(" {:02X}", Buffer[i]);

                            std::println();
                        }
                        #endif

                        midiStream.WriteEvent(midi::SysEx, Buffer.data(), Size);

                        break;
                    }

                  //case 0x99: // Execute external command

                    case 0xC0: // DX7 Function
                    case 0xC1: // DX Parameter
                    case 0xC2: // DX RERF
                    case 0xC3: // TX Function
                    case 0xC5: // FB-01 P Parameter
                    case 0xC7: // TX81Z V VCED
                    case 0xC8: // TX81Z A ACED
                    case 0xC9: // TX81Z P PCED
                    case 0xCC: // DX7-2 R Remote SW
                    case 0xCD: // DX7-2 A ACED
                    case 0xCE: // DX7-2 P PCED
                    case 0xCF: // TX802 P PCED
                    {
                        if (DstChannel == 0xFF)
                            break;

                        static const uint8_t DXParameters[0x10] = { 0x08, 0x00, 0x04, 0x11, 0xFF, 0x15, 0xFF, 0x12, 0x13, 0x10, 0xFF, 0xFF, 0x1B, 0x18, 0x19, 0x1A, };

                        Temp[0] = 0x43; // Yamaha ID
                        Temp[1] = (uint8_t) (0x10 | midiStream.GetChannel());
                        Temp[2] = DXParameters[CmdType & 0x0F];
                        Temp[3] = CmdP1;
                        Temp[4] = CmdP2;
                        Temp[5] = 0xF7;

                        #ifdef _RCP_VERBOSE
                        {
                            std::print("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Yamaha SysEx", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration());

                            for (uint16_t i = 0; i < 6; ++i)
                                std::print(" {:02X}", Temp[i]);

                            std::println();
                        }
                        #endif

                        midiStream.WriteEvent(midi::SysEx, Temp, 6);
                        break;
                    }

                    case 0xC6: // FB-01 S System
                    {
                        if (DstChannel == 0xFF)
                            break;

                        Temp[0] = 0x43; // Yamaha ID
                        Temp[1] = 0x75;
                        Temp[2] = midiStream.GetChannel();
                        Temp[3] = 0x10;
                        Temp[4] = CmdP1;
                        Temp[5] = CmdP2;
                        Temp[6] = 0xF7;

                        #ifdef _RCP_VERBOSE
                        {
                            std::print("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Yamaha SysEx", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration());

                            for (uint16_t i = 0; i < 6; ++i)
                                std::print(" {:02X}", Temp[i]);

                            std::println();
                        }
                        #endif

                        midiStream.WriteEvent(midi::SysEx, Temp, 7);
                        break;
                    }

                    case 0xCA: // TX81Z S System
                    case 0xCB: // TX81Z E Effect
                    {
                        if (DstChannel == 0xFF)
                            break;

                        Temp[0] = 0x43; // Yamaha ID
                        Temp[1] = (uint8_t) (0x10 | midiStream.GetChannel());
                        Temp[2] = 0x10;
                        Temp[3] = (uint8_t) (0x7B + (CmdType - 0xCA)); // command CA -> param = 7B, command CB -> param = 7C
                        Temp[4] = CmdP1;
                        Temp[5] = CmdP2;
                        Temp[6] = 0xF7;

                        #ifdef _RCP_VERBOSE
                        {
                            std::print("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Yamaha SysEx", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration());

                            for (uint16_t i = 0; i < 6; ++i)
                                std::print(" {:02X}", Temp[i]);

                            std::println();
                        }
                        #endif

                        midiStream.WriteEvent(midi::SysEx, Temp, 7);
                        break;
                    }

                    case 0xD0: // Yamaha Base Address
                    {
                        XGParameters[2] = CmdP1;
                        XGParameters[3] = CmdP2;

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Yamaha XG base address {:02X} {:02X}", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), CmdP1, CmdP2);
                    #endif
                        break;
                    }

                    case 0xD1: // Yamaha Device Data
                    {
                        XGParameters[0] = CmdP1;
                        XGParameters[1] = CmdP2;

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Yamaha XG device data {:02X} {:02X}", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), CmdP1, CmdP2);
                    #endif
                        break;
                    }

                    case 0xD2: // Yamaha Address / Parameter
                    {
                        XGParameters[4] = CmdP1;
                        XGParameters[5] = CmdP2;

                        if (DstChannel == 0xFF)
                            break;

                        Temp[0] = 0x43; // Yamaha ID
                        ::memcpy(Temp + 1, &XGParameters[0], 6);
                        Temp[7] = 0xF7;

                        #ifdef _RCP_VERBOSE
                        {
                            std::print("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Yamaha XG SysEx", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration());

                            for (uint16_t i = 0; i < 8; ++i)
                                std::print(" {:02X}", Temp[i]);

                            std::println();
                        }
                        #endif

                        midiStream.WriteEvent(midi::SysEx, Temp, 8);
                        break;
                    }

                    case 0xD3: // Yamaha XG Address / Parameter
                    {
                        XGParameters[4] = CmdP1;
                        XGParameters[5] = CmdP2;

                        if (DstChannel == 0xFF)
                            break;

                        Temp[0] = 0x43; // Yamaha ID
                        Temp[1] = 0x10; // Parameter Change
                        Temp[2] = 0x4C; // XG
                        ::memcpy(Temp + 3, &XGParameters[2], 4);
                        Temp[7] = 0xF7;

                        #ifdef _RCP_VERBOSE
                        {
                            std::print("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Yamaha XG SysEx", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration());

                            for (uint16_t i = 0; i < 8; ++i)
                                std::print(" {:02X}", Temp[i]);

                            std::println();
                        }
                        #endif

                        midiStream.WriteEvent(midi::SysEx, Temp, 8);
                        break;
                    }

                    case 0xDC: // Roland MKS-7
                    {
                        if (DstChannel == 0xFF)
                            break;

                        Temp[0] = 0x41; // Roland ID
                        Temp[1] = 0x32;
                        Temp[2] = midiStream.GetChannel();
                        Temp[3] = CmdP1;
                        Temp[4] = CmdP2;
                        Temp[5] = 0xF7;

                        #ifdef _RCP_VERBOSE
                        {
                            std::print("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Roland MKS-7 SysEx", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration());

                            for (uint16_t i = 0; i < 6; ++i)
                                std::print(" {:02X}", Temp[i]);

                            std::println();
                        }
                        #endif

                        midiStream.WriteEvent(midi::SysEx, Temp, 6);
                        break;
                    }

                    case 0xDD: // Roland Base Address
                    {
                        GSParameters[2] = CmdP1;
                        GSParameters[3] = CmdP2;

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Roland GS base address {:02X} {:02X}", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), CmdP1, CmdP2);
                    #endif
                        break;
                    }

                    case 0xDE: // Roland Parameter
                    {
                        GSParameters[4] = CmdP1;
                        GSParameters[5] = CmdP2;

                        if (DstChannel == 0xFF)
                            break;

                        Temp[0] = 0x41; // Roland ID
                        Temp[1] = GSParameters[0];
                        Temp[2] = GSParameters[1];
                        Temp[3] = 0x12;

                        uint8_t CheckSum = 0;

                        for (uint8_t i = 0; i < 4; ++i)
                        {
                            Temp[4 + i] = GSParameters[2 + i];
                            CheckSum += GSParameters[2 + i];
                        }

                        Temp[8] = (uint8_t) ((0x100 - CheckSum) & 0x7F);
                        Temp[9] = 0xF7;

                        #ifdef _RCP_VERBOSE
                        {
                            std::print("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Roland GS SysEx", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration());

                            for (uint16_t i = 0; i < 10; ++i)
                                std::print(" {:02X}", Temp[i]);

                            std::println();
                        }
                        #endif

                        midiStream.WriteEvent(midi::SysEx, Temp, 10);
                        break;
                    }

                    case 0xDF: // Roland Device
                    {
                        GSParameters[0] = CmdP1;
                        GSParameters[1] = CmdP2;

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Roland GS device {:02X} {:02X}", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), CmdP1, CmdP2);
                    #endif
                        break;
                    }

                    case 0xE1: // Control Change / Program Change (LSB)
                    {
                        if (DstChannel == 0xFF)
                            break;

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Set XG instrument (Control Change 20 {:02X}, Program Change {:02X} 00)", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), CmdP2, CmdP1);
                    #endif

                        midiStream.WriteEvent(midi::ControlChange, 0x20, CmdP2);
                        midiStream.WriteEvent(midi::ProgramChange, CmdP1, 0x00);
                        break;
                    }

                    case 0xE2: // Control Change / Program Change (MSB)
                    {
                        if (DstChannel == 0xFF)
                            break;

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Set GS instrument (Control Change 00 {:02X}, Program Change {:02X} 00)", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), CmdP2, CmdP1);
                    #endif

                        midiStream.WriteEvent(midi::ControlChange, 0x00, CmdP2);
                        midiStream.WriteEvent(midi::ProgramChange, CmdP1, 0x00);
                        break;
                    }

                    case 0xE5: // Key Scan
                    {
                        std::println("Warning: Track {:2}, 0x{:04X}: Key Scan command found.", TrackId, (int) CmdOffset);
                        break;
                    }

                    case 0xE6: // MIDI channel
                    {
                        CmdP1--; // It's same as in the track header, except 1 added.

                        if (CmdP1 & 0x80)
                        {
                            // Ignore the message when the KeepMutedChannels option is off. Else set destination channel to 0xFF to prevent events from being written.
                            if (!_Options.KeepMutedChannels)
                            {
                                DstChannel = 0xFF;
                                SrcChannel = 0x00;
                            }
                        }
                        else
                        {
                            DstChannel = (uint8_t) (CmdP1 >> 4); // port ID
                            SrcChannel = (uint8_t) (CmdP1 & 0x0F); // channel ID

                        #ifdef _RCP_VERBOSE
                            std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Set MIDI channel (MIDI Port {:02X}, Channel Prefix {:02X})", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), DstChannel, SrcChannel);
                        #endif

                            midiStream.WriteMetaEvent(midi::MIDIPort,      &DstChannel, 1);
                            midiStream.WriteMetaEvent(midi::ChannelPrefix, &SrcChannel, 1);
                        }

                        midiStream.SetChannel(SrcChannel);
                        break;
                    }

                    case 0xE7: // Tempo Modifier, P1 = multiplicator (20h = 50%, 40h = 100%, 80h = 200%) + P2 = 0 / Else: Just set tempo, 01..FF - interpolate tempo over P2 ticks.
                    {
                    #ifdef _RCP_VERBOSE
                        if (CmdP2 != 0)
                            std::println("Warning: Track {:2}, 0x{:04X}: Ignoring gradual tempo change. Speed 0x40, P2 = 0x{:02X}.", TrackId, (int) CmdOffset, CmdP2);
                    #endif

                        if (CmdP1 == 0)
                            CmdP1 = 64;

                        const uint32_t Ticks = BPM2Ticks(_Tempo, CmdP1);

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Set tempo to {} bpm / {} ticks.", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), _Tempo, Ticks);
                    #endif

                        midiStream.WriteMetaEvent(midi::SetTempo, Ticks, 3u);
                        break;
                    }

                    case 0xEA: // Channel Pressure (Channel Aftertouch)
                    {
                        if (DstChannel == 0xFF)
                            break;

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Channel Pressure {:02X}", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), CmdP1);
                    #endif

                        midiStream.WriteEvent(midi::ChannelPressure, CmdP1, 0);
                        break;
                    }

                    case 0xEB: // Control Change
                    {
                        if (DstChannel == 0xFF)
                            break;

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Control Change {:02X} {:02X}", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), CmdP1, CmdP2);
                    #endif

                        midiStream.WriteEvent(midi::ControlChange, CmdP1, CmdP2);
                        break;
                    }

                    case 0xEC: // Program Change
                    {
                        if (DstChannel == 0xFF)
                            break;

                        if (CmdP1 < 0x80)
                        {
                        #ifdef _RCP_VERBOSE
                            std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Program Change {:02X}", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), CmdP1);
                        #endif

                            midiStream.WriteEvent(midi::ProgramChange, CmdP1, 0);
                        }
                        else
                        if ((CmdP1 < 0xC0) && (SrcChannel >= 1 && SrcChannel < 9))
                        {
                        #ifdef _RCP_VERBOSE
                            std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: MT-32 instrument change", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration());
                        #endif

                            // Set MT-32 instrument from user bank used by RCP files from Granada X68000.
                            uint8_t PartMemOffset = (uint8_t) ((SrcChannel - 1) << 4);

                            ::memcpy(Temp, MT32PatchChange, 0x07);

                            Temp[0x00] = (uint8_t) ((CmdP1 >> 6) & 0x03);
                            Temp[0x01] = (uint8_t) ((CmdP1 >> 0) & 0x3F);

                            midiStream.WriteRolandSysEx(SysExHeaderMT32, (uint32_t) (0x030000 | PartMemOffset), Temp, 7, 0);
                        }
                        break;
                    }

                    case 0xED: // Note Aftertouch
                    {
                        if (DstChannel == 0xFF)
                            break;

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Key Pressure {:02X} {:02X}", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), CmdP1, CmdP2);
                    #endif

                        midiStream.WriteEvent(midi::KeyPressure, CmdP1, CmdP2);
                        break;
                    }

                    case 0xEE: // Pitch Bend
                    {
                        if (DstChannel == 0xFF)
                            break;

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Pitch Bend Change {:02X} {:02X}", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), CmdP1, CmdP2);
                    #endif

                        midiStream.WriteEvent(midi::PitchBendChange, CmdP1, CmdP2);
                        break;
                    }

                    case 0xF5: // Key Signature Change
                    {
                        RCP2MIDIKeySignature((uint8_t) CmdP0, Temp);

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Key Signature {:02X} {:02X}", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), Temp[0], Temp[1]);
                    #endif

                        midiStream.WriteMetaEvent(midi::KeySignature, Temp, 2);

                        CmdP0 = 0;
                        break;
                    }

                    case 0xF6: // Comment
                    {
                        uint16_t Size = GetCommandListSize(data, size, Offset, MCMD_INI_INCLUDE | MCMD_RET_DATASIZE);

                        if (Buffer.size() < Size)
                            Buffer.resize((size_t) ((Size + 0x0F) & ~0x0F)); // Round up to 0x10.

                        Size = GetCommandList(data, size, Offset, Buffer.data(), Buffer.size(), MCMD_INI_INCLUDE);
                        Size = GetTrimmedLength((char *) Buffer.data(), Size, ' ', false);

                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Meta Data Text \"{}\"", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration(), msc::TextToUTF8((const char *) Buffer.data(), Size).c_str());
                    #endif

                        midiStream.WriteMetaEvent(midi::Text, Buffer.data(), Size);

                        CmdP0 = 0;
                        break;
                    }

                    case 0xF7: // Continuation of previous command
                    {
                    #ifdef _RCP_VERBOSE
                        std::println("Warning: Track {:2}, 0x{:04X}: Unexpected continuation command.", TrackId, (int) CmdOffset);
                    #endif
                        break;
                    }

                    case 0xF8: // Loop End
                    {
                        if (LoopIndex != 0)
                        {
                            Loops[--LoopIndex].Count++;

                            bool TakeLoop = false;

                            // Loops == 0 -> infinite, but some songs also use very high values (like 0xFF) for that.
                            if ((CmdP0 == 0) || (CmdP0 >= 0x7F))
                            {
                                // Infinite loop
                                if ((Loops[LoopIndex].Count < 0x80) && (DstChannel != 0xFF))
                                {
                                #ifdef _RCP_VERBOSE
                                    std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Loop End", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration());
                                #endif

                                    midiStream.WriteEvent(midi::ControlChange, 0x6F, (uint8_t) Loops[LoopIndex].Count); // Encode the loop counter in the meta event.
                                }

                                if (Loops[LoopIndex].Count < track->LoopCount)
                                    TakeLoop = true;
                            }
                            else
                            {
                                if (Loops[LoopIndex].Count < CmdP0)
                                    TakeLoop = true;
                            }

                            if (_Options.WriteBarMarkers)
                            {
                                const auto Text = std::format("Loop {} End ({}/{})", 1 + LoopIndex, Loops[LoopIndex].Count, CmdP0);

                                midiStream.WriteMetaEvent(midi::CueMarker, Text.data(), (uint32_t) Text.size());
                            }

                            if (TakeLoop)
                            {
                                ParentOffset = Loops[LoopIndex].ParentOffset;
                                Offset       = Loops[LoopIndex].StartOffset;

                                ++LoopIndex;
                            }
                        }
                        else
                        {
                        #ifdef _RCP_VERBOSE
                            std::println("Warning: Track {:2}, 0x{:04X}: Loop End without Loop Begin", TrackId, (int) CmdOffset);
                        #endif

                            if (_Options.WriteBarMarkers)
                                midiStream.WriteMetaEvent(midi::CueMarker, "Bad Loop End");
                        }

                        CmdP0 = 0;
                        break;
                    }

                    case 0xF9: // Loop Begin
                    {
                        if (_Options.WriteBarMarkers)
                        {
                            const auto Text = std::format("Loop {} Start", 1 + LoopIndex);

                            midiStream.WriteMetaEvent(midi::CueMarker, Text.data(), (uint32_t) Text.size());
                        }

                        if (LoopIndex < 8)
                        {
                            if (Offset == track->LoopStartOffs && DstChannel != 0xFF)
                            {
                            #ifdef _RCP_VERBOSE
                                std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Loop Begin", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration());
                            #endif

                                midiStream.WriteEvent(midi::ControlChange, 0x6F, 0);
                            }

                            Loops[LoopIndex].ParentOffset = ParentOffset; // Required by YS-2･018.RCP
                            Loops[LoopIndex].StartOffset  = Offset;
                            Loops[LoopIndex].Count        = 0;

                            ++LoopIndex;
                        }
                    #ifdef _RCP_VERBOSE
                        else
                            std::println("Error: Track {}, 0x{:04X}: Trying to do more than 8 nested loops.", TrackId, (int) CmdOffset);
                    #endif

                        CmdP0 = 0;
                        break;
                    }

                    case 0xFC: // Repeat previous bar
                    {
                        // Behaviour of the FC command:
                        // - Already in "repeating bar" mode: return to parent bar (same as FD)
                        // - Else follow chain of FC commands: i.e. "FC -> FC -> FC -> non-FC command" is a valid sequence that is followed to the end.
                        if (ParentOffset == 0)
                        {
                            Offset -= (_Version == 2) ? 0x04 : 0x06;

                            uint16_t MeasureIndex = 0;
                            uint32_t RepeatOffset = 0;

                            do
                            {
                                if (_Version == 2)
                                {
                                    CmdP0 = data[Offset + 0x01];
                                    CmdP1 = data[Offset + 0x02];
                                    CmdP2 = data[Offset + 0x03];

                                    MeasureIndex = (uint16_t) (CmdP0          | ((CmdP1 & 0x03) << 8));
                                    RepeatOffset = (uint32_t)((CmdP1 & ~0x03) | ( CmdP2         << 8));

                                    Offset += 4;
                                }
                                else
                                {
                                    CmdP0       = ReadLE16(&data[Offset + 0x02]);
                                    CmdDuration = ReadLE16(&data[Offset + 0x04]);
                                    MeasureIndex = CmdP0;

                                    // Why has the first command ID 0x30?
                                    RepeatOffset = (uint32_t) (0x002E + (CmdDuration - 0x0030) * 0x06); // Calculate offset from command ID

                                    Offset += 6;
                                }

                                if (_Options.WriteBarMarkers)
                                {
                                    const auto Text = std::format("Repeat Bar {}", 1 + MeasureIndex);

                                    midiStream.WriteMetaEvent(midi::CueMarker, Text.data(), (uint32_t) Text.size());
                                }

                                if (MeasureIndex >= MeasureOffsets.size())
                                {
                                #ifdef _RCP_VERBOSE
                                    std::println("Warning: Track {:2}, 0x{:04X}: Trying to repeat invalid bar {}. Max {} bars.", TrackId, (int) CmdOffset, MeasureIndex, (int) MeasureOffsets.size());
                                #endif
                                    break;
                                }

                                if (TrackHead + RepeatOffset == CmdOffset)
                                    break; // prevent recursion (just for safety)

                                if (ParentOffset == 0) // Necessary for following FC command chain.
                                    ParentOffset = Offset;

                                RepeatMeasureIndex = MeasureIndex;

                                // YS3-25.RCP relies on using the actual offset. (*Some* of its bar numbers are off by 1.)
                                Offset = TrackHead + RepeatOffset;

                                CmdOffset = Offset;
                            }
                            while (data[Offset] == 0xFC);
                        }
                        else
                        {
                        #ifdef _RCP_VERBOSE
                            std::println("Warning: Track {:2}, 0x{:04X}: Leaving recursive repeat bar.", TrackId, (int) CmdOffset);
                        #endif
                            Offset = ParentOffset;

                            ParentOffset = 0;
                            RepeatMeasureIndex = 0xFFFF;
                        }

                        CmdP0 = 0;
                        break;
                    }

                    case 0xFD: // End of Measure
                    {
                        if (MeasureOffsets.size() >= 0x8000) // Prevent infinite loops
                        {
                            StopTrackProcessing = true;
                            break;
                        }

                        if (ParentOffset != 0)
                        {
                            // Return from the repeated measure to the command following the 0xFC origin.
                            Offset = ParentOffset;

                            ParentOffset = 0;
                            RepeatMeasureIndex = 0xFFFF;
                        }

                        // Remember the start of the next measure.
                        MeasureOffsets.push_back(Offset);

                        if (_Options.WriteBarMarkers)
                        {
                            const auto Text = std::format("Bar {}", MeasureOffsets.size());

                            midiStream.WriteMetaEvent(midi::CueMarker, Text.data(), (uint32_t) Text.size());
                        }

                        if (_Options.WolfteamLoopMode && (MeasureOffsets.size() == 2))
                        {
                            LoopIndex = 0;

                            if (DstChannel != 0xFF)
                                midiStream.WriteEvent(midi::ControlChange, 0x6F, 0);

                            Loops[LoopIndex].ParentOffset = ParentOffset;
                            Loops[LoopIndex].StartOffset  = Offset;
                            Loops[LoopIndex].Count        = 0;

                            ++LoopIndex;
                        }

                        CmdP0 = 0;
                        break;
                    }

                    case 0xFE: // Track end
                    {
                        StopTrackProcessing = true;

                        if (_Options.WolfteamLoopMode)
                        {
                            LoopIndex = 0;
                            Loops[LoopIndex].Count++;

                            if ((Loops[LoopIndex].Count < 0x80) && (DstChannel != 0xFF))
                            {
                                midiStream.WriteEvent(midi::ControlChange, 0x6F, (uint8_t) Loops[LoopIndex].Count); // Encode the loop counter in the meta event.

                            #ifdef _RCP_VERBOSE
                                std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} | {:08X}: Loop Begin (RPG Maker)", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration, midiStream.GetDuration());
                            #endif
                            }

                            // Continue expanding this loop?
                            if (Loops[LoopIndex].Count < _Options.RCPLoopExpansion)
                            {
                                ParentOffset = Loops[LoopIndex].ParentOffset;
                                Offset       = Loops[LoopIndex].StartOffset;

                                ++LoopIndex;

                                StopTrackProcessing = false;
                            }
                        }

                        CmdP0 = 0;
                        break;
                    }

                    default:
                    #ifdef _RCP_VERBOSE
                        std::println("    {:04X}: {:02X} {:04X} {:02X} {:02X} {:04X} Unknown command", (int) CmdOffset, CmdType, CmdP0, CmdP1, CmdP2, CmdDuration);
                    #endif
                        break;
                }
            }

            {
                uint32_t Duration = midiStream.GetDuration() + CmdP0;

                if ((StartTick < 0) && (Duration > 0))
                {
                    StartTick += Duration;

                    if (StartTick >= 0)
                    {
                        Duration = (uint32_t) StartTick;
                        StartTick = 0;
                    }
                    else
                        Duration = 0;
                }

                midiStream.SetDuration(Duration);
            }
        }
    }

    if (DstChannel == 0xFF)
        midiStream.SetDuration(0);

    midiStream.SetDuration(midiStream.RunningNotes.Flush(midiStream, false));

    offset = TrackHead + TrackSize;
}

/// <summary>
/// 
/// </summary>
uint16_t rcp_t::GetCommandListSize(const uint8_t * data, size_t size, size_t offset, uint8_t flags) const noexcept
{
    uint16_t Size = (uint16_t) ((flags & MCMD_INI_INCLUDE) ? 1 : 0);

    if (_Version == 2)
    {
        for (size_t i = offset; (i < size) && (data[i] == 0xF7); i += 4)
            Size++;

        if (flags & MCMD_RET_DATASIZE)
            Size *= 2; // 2 data bytes per command
    }
    else
    {
        for (size_t i = offset; (i < size) && (data[i] == 0xF7); i += 6)
            Size++;

        if (flags & MCMD_RET_DATASIZE)
            Size *= 5; // 5 data bytes per command
    }

    return Size;
}

/// <summary>
/// 
/// </summary>
uint16_t rcp_t:: GetCommandList(const uint8_t * srcData, size_t srcSize, size_t & srcOffset, uint8_t * dstData, size_t dstSize, uint8_t flags) const noexcept
{
    size_t SrcOffset = srcOffset;
    size_t DstOffset = 0;

    if (_Version == 2)
    {
        if (flags & MCMD_INI_INCLUDE)
        {
            if (DstOffset + 0x02 > dstSize)
                return 0x00;

            dstData[DstOffset++] = srcData[SrcOffset - 0x02];
            dstData[DstOffset++] = srcData[SrcOffset - 0x01];
        }

        for (; SrcOffset < srcSize && srcData[SrcOffset] == 0xF7; SrcOffset += 0x04)
        {
            if (DstOffset + 0x02 > dstSize)
                break;

            dstData[DstOffset++] = srcData[SrcOffset + 0x02];
            dstData[DstOffset++] = srcData[SrcOffset + 0x03];
        }
    }
    else
    {
        if (flags & MCMD_INI_INCLUDE)
        {
            if (DstOffset + 0x05 > dstSize)
                return 0x00;

            ::memcpy(&dstData[DstOffset], &srcData[SrcOffset - 0x05], 0x05);
            DstOffset += 0x05;
        }

        for (; SrcOffset < srcSize && srcData[SrcOffset] == 0xF7; SrcOffset += 0x06)
        {
            if (DstOffset + 0x05 > dstSize)
                break;

            ::memcpy(&dstData[DstOffset], &srcData[SrcOffset + 0x01], 0x05);
            DstOffset += 0x05;
        }
    }

    srcOffset = SrcOffset;

    return (uint16_t) DstOffset;
}

/// <summary>
/// Converts the time signature from RCP to MIDI.
/// </summary>
static void RCP2MIDITimeSignature(uint8_t numerator, uint8_t denominator, uint8_t data[4])
{
    const uint8_t Base2 = Log2(denominator);

    data[0] = numerator;               // numerator
    data[1] = Base2;                   // log2(denominator)
    data[2] = (uint8_t) (96 >> Base2); // metronome pulse
    data[3] = 8;                       // 32nd notes per 1/4 note
}

/// <summary>
/// Converts the key signature from RCP to MIDI.
/// </summary>
static void RCP2MIDIKeySignature(uint8_t keySignature, uint8_t data[2])
{
    data[0] = (uint8_t) ((keySignature & 0x08) ? -(keySignature & 0x07) /* flats */ : (keySignature & 0x07)); // sharps
    data[1] = (uint8_t) ((keySignature & 0x10) >> 4); // major (0) / minor (1)
}

/// <summary>
/// 
/// </summary>
static uint8_t Log2(uint32_t value)
{
    uint8_t Shift = 0;

    value >>= 1;

    while (value)
    {
        Shift++;
        value >>= 1;
    }

    return Shift;
}

/// <summary>
/// 
/// </summary>
static uint16_t ConvertRCPSysExToMIDISysEx(const uint8_t * srcData, uint16_t srcSize, uint8_t * dstData, uint8_t p1, uint8_t p2, uint8_t channel)
{
    uint8_t Checksum = 0;

    uint16_t n = 0;

    for (uint16_t i = 0; i < srcSize; ++i)
    {
        uint8_t Data = srcData[i];

        if (Data & 0x80)
        {
            switch (Data)
            {
                case 0x80: // Put data value (cmdP1)
                    Data = p1;
                    break;

                case 0x81: // Put data value (cmdP2)
                    Data = p2;
                    break;

                case 0x82: // Put data value (channel)
                    Data = channel;
                    break;

                case 0x83: // Initialize the Roland checksum.
                    Checksum = 0;
                    break;

                case 0x84: // Store the Roland checksum.
                    Data = (uint8_t) ((0x100 - Checksum) & 0x7F);
                    break;

                case 0xF7: // SysEx end
                {
                    dstData[n++] = Data;

                    return n;
                }

                default:
                {
                #ifdef _RCP_VERBOSE
                    std::println("Warning: Unknown SysEx command 0x{:02X} found in SysEx data.", Data);
                #endif
                    break;
                }
            }
        }

        if (!(Data & 0x80))
        {
            dstData[n++] = Data;

            Checksum += Data;
        }
    }

    return n;
}

}
