
/** $VER: DLS.h (2026.12.30) P. Stuer - DLS data types (Based on "Downloadable Sounds Level 2.2 Version 1.0", April 2006) **/

#pragma once

#include "BaseTypes.h"
#include "Definitions.h"

namespace sf::dls
{

#pragma warning(disable: 4820) // x bytes padding

/// <summary>
/// Represents a connection block.
/// </summary>
class connection_block_t
{
public:
    connection_block_t() = default;
    connection_block_t(uint16_t src, uint16_t ctrl, uint16_t dst, uint16_t transform, int32_t scale) noexcept : Source(src), Control(ctrl), Destination(dst), Transform(transform), Scale(scale) { }

public:
    uint16_t Source      = 0; // Specifies the source for the connection. (usSource)
    uint16_t Control     = 0; // Specifies the control for the connection. (usControl)
    uint16_t Destination = 0; // Specifies the destination for the connection. (usDestination)
    uint16_t Transform   = 0; // Specifies the input and output transforms used for the connection. (usTransform)
     int32_t Scale       = 0; // Specifies the scaling value used for the connection. (lScale)

    // Decodes the DLS2 transform word without changing its original representation.
    uint16_t OutputTransform() const noexcept  { return (uint16_t) (Transform & 0x000F); }
    uint16_t ControlTransform() const noexcept { return (uint16_t) ((Transform >> 4) & 0x000F); }
    bool ControlBipolar() const noexcept       { return (Transform & 0x0100) != 0; }
    bool ControlInvert() const noexcept        { return (Transform & 0x0200) != 0; }
    uint16_t SourceTransform() const noexcept  { return (uint16_t) ((Transform >> 10) & 0x000F); }
    bool SourceBipolar() const noexcept        { return (Transform & 0x4000) != 0; }
    bool SourceInvert() const noexcept         { return (Transform & 0x8000) != 0; }
};

/// <summary>
/// Represents an articulator. (2.9 <art1-ck>, Level 1 Articulator Chunk)
/// </summary>
class articulator_t
{
public:
    articulator_t(uint32_t type) : Type(type) { }

    uint32_t Type = 0; // Original chunk ID: FOURCC_ART1 or FOURCC_ART2.
    std::vector<connection_block_t> ConnectionBlocks;
};

/// <summary>
/// Represents a wave link.
/// </summary>
class wave_link_t
{
public:
    wave_link_t() = default;

public:
    uint16_t Options    = 0; // Specifies flag options for this wave link. (fusOptions)
    uint16_t PhaseGroup = 0; // Specifies a group number for samples which are phase locked. (usPhaseGroup)
    uint32_t Channel    = 0; // Specifies the channel placement of the sample. This is used to place mono sounds within a stereo pair or for multi-track placement. (ulChannel)
    uint32_t CueIndex   = 0; // Specifies the 0 based index of the cue entry in the wave pool table. (ulTableIndex)

    static const uint32_t WAVELINK_CHANNEL_LEFT   = 0x0001;
    static const uint32_t WAVELINK_CHANNEL_RIGHT  = 0x0002;

    static const uint16_t F_WAVELINK_PHASE_MASTER = 0x0001; // This link is the master in a group of phase locked wave links.
    static const uint16_t F_WAVELINK_MULTICHANNEL = 0x0002; // The Channel field provides the channel steering information and all the channel steering data in the articulation chunk should be ignored.
};

/// <summary>
/// Represents the parameters of a sample loop.
/// </summary>
class wave_sample_loop_t
{
public:
    wave_sample_loop_t(uint32_t type, uint32_t start, uint32_t length) noexcept : Type(type), Start(start), Length(length) { }

public:
    uint32_t Type;      // Loop type
    uint32_t Start;     // Start point of the loop in samples as an absolute offset from the beginning of the data in the "data" subchunk of the "wave-list" wave file chunk.
    uint32_t Length;    // Length of the loop in samples.

    static const uint32_t WLOOP_TYPE_FORWARD = 0; // Forward loop
    static const uint32_t WLOOP_TYPE_RELEASE = 1; // Loop and release (Level 2)
};

/// <summary>
/// Represents a wave sample. (1.14.10 Wave Sample)
/// </summary>
class wave_sample_t
{
public:
    wave_sample_t() = default;

    bool IsInitialized() const noexcept { return (UnityNote != 0xFFFF); }

public:
    uint16_t UnityNote  = 0xFFFF; // Specifies the MIDI note which will replay the sample at original pitch. This value ranges from 0 to 127 (a value of 60 represents Middle C, as defined by the MIDI specification).
     int16_t FineTune   = 0;      // Specifies the tuning offset from the UnityNote in 16 bit relative pitch.
     int32_t Gain       = 0;      // Specifies the gain to be applied to this sample in 32 bit relative gain units. This is used primarily to balance multi-sample splits.
    uint32_t Options    = 0;      // Specifies flag options for the digital audio sample. Flags are defined for disabling 16 bit to 8-bit truncation of samples and compression of samples by the driver.

    std::vector<wave_sample_loop_t> Loops;

    static const uint32_t F_WSMP_NO_TRUNCATION  = 0x0001; // The synthesis engine is not allowed to truncate the bit depth of the sample if it cannot synthesize at the bit depth of the digital audio.
    static const uint32_t F_WSMP_NO_COMPRESSION = 0x0002; // The synthesis engine is not allowed to use compression for the digital audio sample.
};

/// <summary>
/// Represents an instrument region.
/// </summary>
class region_t
{
public:
    region_t() = default;

    region_t(uint16_t lowKey, uint16_t highKey, uint16_t lowVelocity, uint16_t highVelocity, uint16_t options, uint16_t keyGroup, uint16_t layer)
    {
        LowKey = lowKey;
        HighKey = highKey;
        LowVelocity = lowVelocity;
        HighVelocity = highVelocity;
        Options = options;
        KeyGroup = keyGroup;
        Layer = layer;
    }

public:
    uint16_t LowKey       = 0; // Key range
    uint16_t HighKey      = 0;
    uint16_t LowVelocity  = 0; // Velocity range
    uint16_t HighVelocity = 0;
    uint16_t Options      = 0; // Synthesis options
    uint16_t KeyGroup     = 0; // Key group for a drum instrument
    uint16_t Layer        = 0; // Editing layer

    wave_sample_t WaveSample;
    wave_link_t WaveLink;

    std::vector<articulator_t> Articulators;
    bool HasArticulationList = false; // Distinguishes an absent LIST from an explicitly empty LIST.

    static const uint16_t F_RGN_OPTION_SELFNONEXCLUSIVE = 0x0001; // If a second Note-On of the same note is received by the synthesis engine, then the second note will be played as well as the first.
};

/// <summary>
/// Represents an instrument.
/// </summary>
class instrument_t
{
public:
    instrument_t() = default;

public:
    std::string Name;

    uint8_t BankMSB   = 0; // CC0
    uint8_t BankLSB   = 0; // CC32
    uint8_t Program   = 0;
    bool IsPercussion = false;

    std::vector<region_t> Regions;
    std::vector<articulator_t> Articulators;

    properties_t Properties;

    // Simple region-level replacement policy. DLS2 connection-level merging belongs in the synthesizer.
    const std::vector<articulator_t> & GetArticulators(const region_t & region) const noexcept
    {
        return region.HasArticulationList ? region.Articulators : Articulators;
    }
};

/// <summary>
/// Represents a wave in the wave pool.
/// </summary>
class wave_t
{
public:
    wave_t() = default;

public:
    std::string Name;

    // Wave Format
    uint16_t FormatTag      = WAVE_FORMAT_PCM;
    uint16_t Channels       = 1;
    uint32_t SamplesPerSec  = 0;
    uint32_t AvgBytesPerSec = 0;
    uint16_t BlockAlign     = 0;

    uint16_t BitsPerSample  = 16;

    wave_sample_t WaveSample;
    std::vector<uint8_t> Data;

    uint32_t PoolOffset     = 0; // Offset of the LIST wave chunk relative to the beginning of the wave pool data.

    properties_t Properties;
};

/// <summary>
/// Represents a DLS-compliant collection.
/// </summary>
class collection_t
{
public:
    collection_t() = default;

public:
    properties_t Properties;

    // Represents the version of the contents of the soundfont.
    uint16_t Major    = 0;
    uint16_t Minor    = 0;
    uint16_t Revision = 0;
    uint16_t Build    = 0;

    std::vector<instrument_t> Instruments;
    std::vector<wave_t> Waves;
    std::vector<uint32_t> Cues;
};

#pragma warning(default: 4820) // x bytes padding

}

// "insh" chunk
struct midi_locale_t
{
    uint32_t Bank;
    uint32_t Instrument;
};
