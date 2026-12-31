
/** $VER: DLSReader.cpp (2026.12.30) P. Stuer - Implements a reader for a DLS-compliant collection. **/

#include "pch.h"

#include <CppCoreCheck/Warnings.h>

#pragma warning(disable: 4100 4505 4625 4626 4710 4711 4738 5045 ALL_CPPCORECHECK_WARNINGS)

#define __TRACE
#define __DEEP_TRACE

#include "DLSReader.h"
#include "Exception.h"
#include "Encoding.h"

#include <functional>

using namespace sf::dls;

/// <summary>
/// Removes leading whitespace.
/// </summary>
static std::string ltrim(const std::string & s)
{
    auto it = std::find_if(s.begin(), s.end(), [](unsigned char ch) { return !std::isspace(ch); });

    return std::string(it, s.end());
}

/// <summary>
/// Removes trailing whitespace.
/// </summary>
static std::string rtrim(const std::string & s)
{
    auto it = std::find_if(s.rbegin(), s.rend(), [](unsigned char ch)
    {
        return !std::isspace(ch);
    });

    return std::string(s.begin(), it.base());
}

/// <summary>
/// Removes leading and trailing whitespace.
/// </summary>
static std::string trim(const std::string & s)
{
    return ltrim(rtrim(s));
}

/// <summary>
/// Inherits wave-level sample parameters for regions without their own wsmp chunk. Wave links index the pool table, whose entries are offsets into the wave pool.
/// </summary>
static void InheritWaveSamples(collection_t & dls)
{
    for (auto & Instrument : dls.Instruments)
    {
        for (auto & Region : Instrument.Regions)
        {
            if (Region.WaveSample.IsInitialized())
                continue;

            if (Region.WaveLink.CueIndex >= dls.Cues.size())
                throw sf::exception("Invalid wave pool cue index");

            const uint32_t Offset = dls.Cues[Region.WaveLink.CueIndex];

            const auto it = std::find_if(dls.Waves.begin(), dls.Waves.end(), [Offset](const wave_t & Wave)
            {
                return Wave.PoolOffset == Offset;
            });

            if (it == dls.Waves.end())
                throw sf::exception("Invalid wave pool offset");

            if (it->WaveSample.IsInitialized())
                Region.WaveSample = it->WaveSample;
        }
    }
}

/// <summary>
/// Processes the complete collection.
/// </summary>
void reader_t::Process(collection_t & dls, const reader_options_t & options)
{
    _Options = options;

    TRACE_RESET();
    TRACE_INDENT();

    uint32_t FormType;

    ReadHeader(FormType);

    if (FormType != FOURCC_DLS)
        throw sf::exception("Unexpected header type");

    TRACE_FORM(FormType, _Header.Size);
    TRACE_INDENT();

    std::function<bool(const riff::chunk_header_t & ch)> ChunkHandler = [this, &options, &dls, &ChunkHandler](const riff::chunk_header_t & ch) -> bool
    {
        switch (ch.Id)
        {
            // The Collection Header chunk defines an instrument collection.
            case FOURCC_COLH:
            {
                TRACE_CHUNK(ch.Id, ch.Size);
                TRACE_INDENT();

                uint32_t InstrumentCount; // cInstruments, Specifies the count of instruments in this collection, and indicates the number of instrument chunks in the ‘lins’ list.

                if (ch.Size < sizeof(InstrumentCount))
                    throw sf::exception("Invalid collection header chunk");

                Read(InstrumentCount);

                dls.Instruments.reserve(InstrumentCount);

                #ifdef __DEEP_TRACE
                ::printf("%*s%d instruments\n", __TRACE_LEVEL * 4, "", InstrumentCount);
                #endif

                TRACE_UNINDENT();
                break;
            }

            // The Version chunk defines an optional version stamp within a collection. It indicates the version of the contents of the file, not the DLS specification level.
            case FOURCC_VERS:
            {
                TRACE_CHUNK(ch.Id, ch.Size);
                TRACE_INDENT();

                uint32_t dwVersionMS;
                uint32_t dwVersionLS;

                if (ch.Size < sizeof(dwVersionMS) + sizeof(dwVersionLS))
                    throw sf::exception("Invalid version chunk");

                Read(dwVersionMS);
                Read(dwVersionLS);

                dls.Major    = HIWORD(dwVersionMS);
                dls.Minor    = LOWORD(dwVersionMS);
                dls.Revision = HIWORD(dwVersionLS);
                dls.Build    = LOWORD(dwVersionLS);

                #ifdef __DEEP_TRACE
                ::printf("%*sVersion: %d.%d.%d.%d\n", __TRACE_LEVEL * 4, "", dls.Major, dls.Minor, dls.Revision, dls.Build);
                #endif

                TRACE_UNINDENT();
                break;
            }

            // The DLSID chunk defines an optional globally unique identifier (DLSID) for a complete <DLS-form> or for an element within it.
            case FOURCC_DLID:
            {
                TRACE_CHUNK(ch.Id, ch.Size);
                TRACE_INDENT();

                GUID Id = {};

                Read(&Id.Data1, sizeof(Id.Data1));
                Read(&Id.Data2, sizeof(Id.Data2));
                Read(&Id.Data3, sizeof(Id.Data3));
                Read(&Id.Data4, sizeof(Id.Data4));

                WCHAR Text[32] = {};

                (void) ::StringFromGUID2(Id, Text, _countof(Text));

                #ifdef __DEEP_TRACE
                ::printf("%*sId: %s\n", __TRACE_LEVEL * 4, "", msc::WideToUTF8(Text).c_str());
                #endif

                TRACE_UNINDENT();
                break;
            }

            // The Pool Table chunk contains a list of cross-reference entries to digital audio data within the wave pool.
            case FOURCC_PTBL:
            {
                TRACE_CHUNK(ch.Id, ch.Size);
                TRACE_INDENT();

                uint32_t Size;      // Specifies the size of the structure in bytes.

                Read(Size);

                uint32_t CueCount;  // Specifies the number (count) of <poolcue> records that are contained in the <ptbl-ck> chunk.

                Read(CueCount);

                // The cue records follow the variable-sized pool table header.
                if ((ch.Size < 8) || (Size < 8) || (Size > ch.Size) || (CueCount > (ch.Size - Size) / sizeof(uint32_t)))
                    throw sf::exception("Invalid pool table chunk");

                dls.Cues.reserve(CueCount);

                if (Size > 8)
                    Skip(Size - 8);

                #ifdef __DEEP_TRACE
                ::printf("%*sCues: %d\n", __TRACE_LEVEL * 4, "", CueCount);
                #endif

                {
                    TRACE_INDENT();

                    while (CueCount != 0)
                    {
                        uint32_t Offset; // Specifies the absolute offset in bytes from the beginning of the wave pool data to the correct entry in the wave pool.

                        Read(Offset);

                        dls.Cues.push_back(Offset);

                        #ifdef __DEEP_TRACE
                        ::printf("%*sOffset: %8d\n", __TRACE_LEVEL * 4, "", Offset);
                        #endif

                        --CueCount;
                    }

                    TRACE_UNINDENT();
                }

                TRACE_UNINDENT();
                break;
            }

            // A LIST chunk contains an ordered sequence of subchunks.
            case FOURCC_LIST:
            {
                uint32_t ListType;

                if (ch.Size < sizeof(ListType))
                    throw sf::exception("Invalid LIST chunk size");

                Read(ListType);

                TRACE_LIST(ListType, ch.Size);
                TRACE_INDENT();

                switch (ListType)
                {
                    // Instrument List
                    case FOURCC_LINS:
                    {
                        ReadInstruments(ch, dls.Instruments);
                        break;
                    }

                    // Wave Pool
                    case FOURCC_WVPL:
                    {
                        ReadWaves(ch, dls.Waves);
                        break;
                    }

                    default:
                        ReadChunks(ch.Size - sizeof(ListType), ChunkHandler);
                }

                TRACE_UNINDENT();
                break;
            }

            default:
            {
                if ((ch.Id & mmioFOURCC(0xFF, 0, 0, 0)) == mmioFOURCC('I', 0, 0, 0))
                {
                    HandleIxxx(ch.Id, ch.Size, dls.Properties);
                }
                else
                {
                    TRACE_CHUNK(ch.Id, ch.Size);

                    SkipChunk(ch);
                }
            }
        }

        return true;
    };

    ReadChunks(ChunkHandler);

    // A wave link indexes the pool table, not necessarily the wave list directly. Validate the cue index here, after all top-level chunks have been read.
    if (!dls.Cues.empty())
    {
        for (const auto & Instrument : dls.Instruments)
        {
            for (const auto & Region : Instrument.Regions)
            {
                if (Region.WaveLink.CueIndex >= dls.Cues.size())
                    throw sf::exception("Invalid wave pool cue index");
            }
        }
    }

    InheritWaveSamples(dls);

    TRACE_UNINDENT(); // FORM

    TRACE_UNINDENT(); // File
}

/// <summary>
/// Read the instrument list.
/// </summary>
void reader_t::ReadInstruments(const riff::chunk_header_t & ch, std::vector<instrument_t> & instruments)
{
    std::function<bool(const riff::chunk_header_t & ch)> ChunkHandler = [this, &instruments, &ChunkHandler](const riff::chunk_header_t & ch) -> bool
    {
        switch (ch.Id)
        {
            // A LIST chunk contains an ordered sequence of subchunks.
            case FOURCC_LIST:
            {
                uint32_t ListType;

                if (ch.Size < sizeof(ListType))
                    throw sf::exception("Invalid LIST chunk size");

                Read(ListType);

                TRACE_LIST(ListType, ch.Size);
                TRACE_INDENT();

                switch (ListType)
                {
                    case FOURCC_INS:
                    {
                        instruments.push_back(instrument_t());

                        ReadInstrument(ch, instruments.back());
                        break;
                    }

                    default:
                        ReadChunks(ch.Size - sizeof(ListType), ChunkHandler);
                }

                TRACE_UNINDENT();
                break;
            }

            default:
            {
                if ((ch.Id & mmioFOURCC(0xFF, 0, 0, 0)) == mmioFOURCC('I', 0, 0, 0))
                {
                    properties_t Properties;

                    HandleIxxx(ch.Id, ch.Size, Properties);
                }
                else
                {
                    TRACE_CHUNK(ch.Id, ch.Size);

                    SkipChunk(ch);
                }
            }
        }

        return true;
    };

    ReadChunks(ch.Size - sizeof(ch.Id), ChunkHandler);
}

/// <summary>
/// Reads an instrument.
/// </summary>
void reader_t::ReadInstrument(const riff::chunk_header_t & ch, instrument_t & instrument)
{
    std::function<bool(const riff::chunk_header_t & ch)> ChunkHandler = [this, &instrument, &ChunkHandler](const riff::chunk_header_t & ch) -> bool
    {
        switch (ch.Id)
        {
            // The Instrument Header chunk defines an instrument within a collection.
            case FOURCC_INSH:
            {
                // The instrument header determines the number of regions in an instrument, as well as its bank and program numbers.
                TRACE_CHUNK(ch.Id, ch.Size);
                TRACE_INDENT();

                uint32_t RegionCount;   // Specifies the count of regions for this instrument. (cRegions)
                uint32_t Bank;          // Specifies the MIDI bank location. Bits 0-6 are defined as MIDI CC32 and bits 8-14 are defined as MIDI CC0. (ulBank)
                uint32_t Program;       // Specifies the MIDI Program Change (PC) value. Bits 0-6. (ulInstrument)

                if (ch.Size < 3 * sizeof(uint32_t))
                    throw sf::exception("Invalid instrument header chunk");

                Read(RegionCount);
                Read(Bank);
                Read(Program);

                instrument.Regions.reserve(RegionCount);

                instrument.BankMSB      = (Bank >> 8) & 0x7F;
                instrument.BankLSB      = Bank & 0x7F;
                instrument.Program      = Program & 0x7F;
                instrument.IsPercussion = ((Bank & F_INSTRUMENT_DRUMS) != 0);

                #ifdef __DEEP_TRACE
                ::printf("%*sRegions: %d, Bank: CC0 0x%02X CC32 0x%02X (MMA %d), Is Percussion: %s, Program: %d\n", __TRACE_LEVEL * 4, "", RegionCount, instrument.BankMSB, instrument.BankLSB, ((instrument.BankMSB * 128) + instrument.BankLSB), instrument.IsPercussion ? "true" : "false", instrument.Program);
                #endif

                TRACE_UNINDENT();
                break;
            }

            // A LIST chunk contains an ordered sequence of subchunks.
            case FOURCC_LIST:
            {
                uint32_t ListType;

                if (ch.Size < sizeof(ListType))
                    throw sf::exception("Invalid LIST chunk size");

                Read(ListType);

                TRACE_LIST(ListType, ch.Size);
                TRACE_INDENT();

                switch (ListType)
                {
                    case FOURCC_LRGN:
                    {
                        ReadRegions(ch, instrument.Regions);
                        break;
                    }

                    case FOURCC_LART:
                    case FOURCC_LAR2:
                    {
                        ReadArticulators(ch, instrument.Articulators);
                        break;
                    }

                    default:
                        ReadChunks(ch.Size - sizeof(ListType), ChunkHandler);
                }

                TRACE_UNINDENT();
                break;
            }

            default:
            {
                if ((ch.Id & mmioFOURCC(0xFF, 0, 0, 0)) == mmioFOURCC('I', 0, 0, 0))
                {
                    HandleIxxx(ch.Id, ch.Size, instrument.Properties);
                }
                else
                {
                    TRACE_CHUNK(ch.Id, ch.Size);

                    SkipChunk(ch);
                }
            }
        }

        return true;
    };

    ReadChunks(ch.Size - sizeof(ch.Id), ChunkHandler);

    instrument.Name = rtrim(GetPropertyValue(instrument.Properties, FOURCC_INAM));
}

/// <summary>
/// Read the regions of an instrument.
/// </summary>
void reader_t::ReadRegions(const riff::chunk_header_t & ch, std::vector<region_t> & regions)
{
    std::function<bool(const riff::chunk_header_t & ch)> ChunkHandler = [this, &regions, &ChunkHandler](const riff::chunk_header_t & ch) -> bool
    {
        switch (ch.Id)
        {
            // A LIST chunk contains an ordered sequence of subchunks.
            case FOURCC_LIST:
            {
                uint32_t ListType;

                if (ch.Size < sizeof(ListType))
                    throw sf::exception("Invalid LIST chunk size");

                Read(ListType);

                TRACE_LIST(ListType, ch.Size);
                TRACE_INDENT();

                switch (ListType)
                {
                    case FOURCC_RGN:
                    case FOURCC_RGN2:
                    {
                        regions.push_back(region_t());

                        ReadRegion(ch, regions.back());
                        break;
                    }

                    default:
                        ReadChunks(ch.Size - sizeof(ListType), ChunkHandler);
                }

                TRACE_UNINDENT();
                break;
            }

            default:
            {
                if ((ch.Id & mmioFOURCC(0xFF, 0, 0, 0)) == mmioFOURCC('I', 0, 0, 0))
                {
                    properties_t Properties;

                    HandleIxxx(ch.Id, ch.Size, Properties);
                }
                else
                {
                    TRACE_CHUNK(ch.Id, ch.Size);

                    SkipChunk(ch);
                }
            }
        }

        return true;
    };

    ReadChunks(ch.Size - sizeof(ch.Id), ChunkHandler);
}

/// <summary>
/// Read a region.
/// </summary>
void reader_t::ReadRegion(const riff::chunk_header_t & ch, region_t & region)
{
    bool HasRegionHeader = false;
    bool HasWaveLink     = false;

    std::function<bool(const riff::chunk_header_t & ch)> ChunkHandler = [this, &region, &HasRegionHeader, &HasWaveLink, &ChunkHandler](const riff::chunk_header_t & ch) -> bool
    {
        switch (ch.Id)
        {
            // A LIST chunk contains an ordered sequence of subchunks.
            case FOURCC_LIST:
            {
                uint32_t ListType;

                if (ch.Size < sizeof(ListType))
                    throw sf::exception("Invalid LIST chunk size");

                Read(ListType);

                TRACE_LIST(ListType, ch.Size);
                TRACE_INDENT();

                switch (ListType)
                {
                    case FOURCC_LART:
                    case FOURCC_LAR2:
                    {
                        region.HasArticulationList = true;

                        ReadArticulators(ch, region.Articulators);
                        break;
                    }

                    default:
                        ReadChunks(ch.Size - sizeof(ListType), ChunkHandler);
                }

                TRACE_UNINDENT();
                break;
            }

            // The Region Header defines a region within an instrument.
            case FOURCC_RGNH:
            {
                // A region defines the key range and velocity range used by the control logic to select the sample. It also determines a preset value for the overall amplitude of the sample and a preset tuning.
                TRACE_CHUNK(ch.Id, ch.Size);
                TRACE_INDENT();

                if (ch.Size < 12)
                    throw sf::exception("Invalid region header chunk");

                HasRegionHeader = true;

                Read(region.LowKey);
                Read(region.HighKey);
                Read(region.LowVelocity);
                Read(region.HighVelocity);
                Read(region.Options);
                Read(region.KeyGroup);

                if (ch.Size >= 14)
                    Read(region.Layer);

                // Some DLS banks use 0..0 to represent the complete velocity range.
                if ((region.LowVelocity == 0) && (region.HighVelocity == 0))
                    region.HighVelocity = 127;

                #ifdef __DEEP_TRACE
                ::printf("%*sKey: %3d - %3d, Velocity: %3d - %3d, Non exclusive: %d, Key Group: %d, Editing Layer: %d\n", __TRACE_LEVEL * 4, "", region.LowKey, region.HighKey, region.LowVelocity, region.HighVelocity, region.Options, region.KeyGroup, region.Layer);
                #endif

                TRACE_UNINDENT();
                break;
            }

            // The Wave Sample chunk describes the minimum necessary information needed to allow a synthesis engine to use a WAVE chunk.
            case FOURCC_WSMP:
            {
                ReadWaveSample(ch, region.WaveSample);
                break;
            }

            // The Wave Link chunk specifies where the wave data can be found for an instrument region in a DLS file.
            case FOURCC_WLNK:
            {
                TRACE_CHUNK(ch.Id, ch.Size);
                TRACE_INDENT();

                if (ch.Size < 12)
                    throw sf::exception("Invalid wave link chunk");

                HasWaveLink = true;

                Read(region.WaveLink.Options);
                Read(region.WaveLink.PhaseGroup);
                Read(region.WaveLink.Channel);
                Read(region.WaveLink.CueIndex);

                #ifdef __DEEP_TRACE
                ::printf("%*sOptions: 0x%08X, PhaseGroup: %d, Channel: %d, TableIndex: %d\n", __TRACE_LEVEL * 4, "", region.WaveLink.Options, region.WaveLink.PhaseGroup, region.WaveLink.Channel, region.WaveLink.CueIndex);
                #endif

                TRACE_UNINDENT();
                break;
            }

            default:
            {
                if ((ch.Id & mmioFOURCC(0xFF, 0, 0, 0)) == mmioFOURCC('I', 0, 0, 0))
                {
                    properties_t Properties;

                    HandleIxxx(ch.Id, ch.Size, Properties);
                }
                else
                {
                    TRACE_CHUNK(ch.Id, ch.Size);

                    SkipChunk(ch);
                }
            }
        }

        return true;
    };

    ReadChunks(ch.Size - sizeof(ch.Id), ChunkHandler);

    if (!HasRegionHeader)
        throw sf::exception("Missing region header chunk");

    if (!HasWaveLink)
        throw sf::exception("Missing wave link chunk");
}

/// <summary>
/// Reads the articulators.
/// </summary>
void reader_t::ReadArticulators(const riff::chunk_header_t & ch, std::vector<articulator_t> & articulators)
{
    std::function<bool(const riff::chunk_header_t & ch)> ChunkHandler = [this, &articulators, &ChunkHandler](const riff::chunk_header_t & ch) -> bool
    {
        switch (ch.Id)
        {
            // A LIST chunk contains an ordered sequence of subchunks.
            case FOURCC_LIST:
            {
                uint32_t ListType;

                if (ch.Size < sizeof(ListType))
                    throw sf::exception("Invalid LIST chunk size");

                Read(ListType);

                TRACE_LIST(ListType, ch.Size);
                TRACE_INDENT();

                ReadChunks(ch.Size - sizeof(ListType), ChunkHandler);

                TRACE_UNINDENT();
                break;
            }

            // The Level 1 Articulator chunk specifies parameters which modify the playback of a wave file used in downloadable instruments.
            case FOURCC_ART1:
            {
                articulators.push_back(articulator_t(ch.Id));

                TRACE_CHUNK(ch.Id, ch.Size);
                TRACE_INDENT();

                uint32_t Size;
                uint32_t ConnectionBlockCount;

                if (ch.Size < 8)
                    throw sf::exception("Invalid articulator chunk");

                Read(Size);
                Read(ConnectionBlockCount);

                if ((Size < 8) || (Size > ch.Size) || (ConnectionBlockCount > (ch.Size - Size) / 12))
                    throw sf::exception("Invalid articulator connection block count");

                if (Size > 8)
                    Skip(Size - 8);

                auto & Articulator = articulators.back();

                Articulator.ConnectionBlocks.reserve(ConnectionBlockCount);

                #ifdef __DEEP_TRACE
                ::printf("%*sConnection Blocks: %d\n", __TRACE_LEVEL * 4, "", ConnectionBlockCount);
                #endif

                {
                    TRACE_INDENT();

                    while (ConnectionBlockCount != 0)
                    {
                        Articulator.ConnectionBlocks.push_back(connection_block_t());

                        auto & ConnectionBlock = Articulator.ConnectionBlocks.back();

                        Read(ConnectionBlock.Source);
                        Read(ConnectionBlock.Control);
                        Read(ConnectionBlock.Destination);
                        Read(ConnectionBlock.Transform);
                        Read(ConnectionBlock.Scale);

                        #ifdef __DEEP_TRACE
                        ::printf("%*sSource: %d, Control: %3d, Destination: %3d, Transform: %d, Scale: %10d\n", __TRACE_LEVEL * 4, "", ConnectionBlock.Source, ConnectionBlock.Control, ConnectionBlock.Destination, ConnectionBlock.Transform, ConnectionBlock.Scale);
                        #endif

                        --ConnectionBlockCount;
                    }

                    TRACE_UNINDENT();
                }

                TRACE_UNINDENT();
                break;
            }

            // The Level 2 Articulator chunk specifies parameters which modify the playback of a sample used in DLS Level 2 downloadable instruments.
            case FOURCC_ART2:
            {
                articulators.push_back(articulator_t(ch.Id));

                TRACE_CHUNK(ch.Id, ch.Size);
                TRACE_INDENT();

                uint32_t Size;
                uint32_t ConnectionBlockCount;

                if (ch.Size < 8)
                    throw sf::exception("Invalid articulator chunk");

                Read(&Size, sizeof(Size));
                Read(&ConnectionBlockCount, sizeof(ConnectionBlockCount));

                if ((Size < 8) || (Size > ch.Size) || (ConnectionBlockCount > (ch.Size - Size) / 12))
                    throw sf::exception("Invalid articulator connection block count");

                if (Size > 8)
                    Skip(Size - 8);

                auto & Articulator = articulators.back();

                Articulator.ConnectionBlocks.reserve(ConnectionBlockCount);

                #ifdef __DEEP_TRACE
                ::printf("%*sConnection Blocks: %d\n", __TRACE_LEVEL * 4, "", ConnectionBlockCount);
                #endif

                {
                    TRACE_INDENT();

                    while (ConnectionBlockCount != 0)
                    {
                        Articulator.ConnectionBlocks.push_back(connection_block_t());

                        auto & ConnectionBlock = Articulator.ConnectionBlocks.back();

                        Read(ConnectionBlock.Source);
                        Read(ConnectionBlock.Control);
                        Read(ConnectionBlock.Destination);
                        Read(ConnectionBlock.Transform);
                        Read(ConnectionBlock.Scale);

                        #ifdef __DEEP_TRACE
                        ::printf("%*sSource: %d, Control: %3d, Destination: %3d, Transform: %d, Scale: %+11d\n", __TRACE_LEVEL * 4, "", ConnectionBlock.Source, ConnectionBlock.Control, ConnectionBlock.Destination, ConnectionBlock.Transform, ConnectionBlock.Scale);
                        #endif

                        --ConnectionBlockCount;
                    }

                    TRACE_UNINDENT();
                }

                TRACE_UNINDENT();
                break;
            }

            default:
            {
                if ((ch.Id & mmioFOURCC(0xFF, 0, 0, 0)) == mmioFOURCC('I', 0, 0, 0))
                {
                    properties_t Properties;

                    HandleIxxx(ch.Id, ch.Size, Properties);
                }
                else
                {
                    TRACE_CHUNK(ch.Id, ch.Size);

                    SkipChunk(ch);
                }
            }
        }

        return true;
    };

    ReadChunks(ch.Size - sizeof(ch.Id), ChunkHandler);
}

/// <summary>
/// Read the waves.
/// </summary>
void reader_t::ReadWaves(const riff::chunk_header_t & ch, std::vector<wave_t> & waves)
{
    const auto PoolStart = _Stream->GetOffset();

    std::function<bool(const riff::chunk_header_t & ch)> ChunkHandler = [this, &waves, &PoolStart, &ChunkHandler](const riff::chunk_header_t & ch) -> bool
    {
        switch (ch.Id)
        {
            // A LIST chunk contains an ordered sequence of subchunks.
            case FOURCC_LIST:
            {
                uint32_t ListType;

                if (ch.Size < sizeof(ListType))
                    throw sf::exception("Invalid LIST chunk size");

                Read(ListType);

                TRACE_LIST(ListType, ch.Size);
                TRACE_INDENT();

                switch (ListType)
                {
                    case FOURCC_wave:
                    {
                        // The callback starts after the LIST header and the wave list type.
                        const auto Position = _Stream->GetOffset();
                        const auto HeaderSize = sizeof(riff::chunk_header_t) + sizeof(ListType);

                        if ((Position < PoolStart + HeaderSize) || (Position - PoolStart - HeaderSize > UINT32_MAX))
                            throw sf::exception("Invalid wave pool offset");

                        waves.push_back(wave_t());
                        waves.back().PoolOffset = (uint32_t) (Position - PoolStart - HeaderSize);

                        ReadWave(ch, waves.back());
                        break;
                    }

                    default:
                        ReadChunks(ch.Size - sizeof(ListType), ChunkHandler);
                }

                TRACE_UNINDENT();
                break;
            }

            default:
            {
                if ((ch.Id & mmioFOURCC(0xFF, 0, 0, 0)) == mmioFOURCC('I', 0, 0, 0))
                {
                    properties_t Properties;

                    HandleIxxx(ch.Id, ch.Size, Properties);
                }
                else
                {
                    TRACE_CHUNK(ch.Id, ch.Size);

                    SkipChunk(ch);
                }
            }
        }

        return true;
    };

    ReadChunks(ch.Size - sizeof(ch.Id), ChunkHandler);
}

/// <summary>
/// Reads a wave.
/// </summary>
void reader_t::ReadWave(const riff::chunk_header_t & ch, wave_t & wave)
{
    std::function<bool(const riff::chunk_header_t & ch)> ChunkHandler = [this, &wave, &ChunkHandler](const riff::chunk_header_t & ch) -> bool
    {
        switch (ch.Id)
        {
            // The Wave Format chunk specifies the format of the wave data.
            case FOURCC_FMT:
            {
                TRACE_CHUNK(ch.Id, ch.Size);
                TRACE_INDENT();

                uint32_t Size = ch.Size;

                if (Size < 14)
                    throw sf::exception("Invalid wave format chunk");

                Read(wave.FormatTag);
                Read(wave.Channels);
                Read(wave.SamplesPerSec);
                Read(wave.AvgBytesPerSec);
                Read(wave.BlockAlign);

                Size -= sizeof(wave.FormatTag) + sizeof(wave.Channels) + sizeof(wave.SamplesPerSec) + sizeof(wave.AvgBytesPerSec) + sizeof(wave.BlockAlign);

                #ifdef __DEEP_TRACE
                ::printf("%*sFormat: 0x%04X, Channels: %d, SamplesPerSec: %d, AvgBytesPerSec: %d, BlockAlign: %d\n", __TRACE_LEVEL * 4, "",
                    wave.FormatTag, wave.Channels, wave.SamplesPerSec, wave.AvgBytesPerSec, wave.BlockAlign);
                #endif

                if (wave.FormatTag == WAVE_FORMAT_PCM)
                {
                    if (Size < sizeof(wave.BitsPerSample))
                        throw sf::exception("Invalid PCM wave format chunk");

                    Read(wave.BitsPerSample);

                    Size -= sizeof(wave.BitsPerSample);

                    #ifdef __DEEP_TRACE
                    ::printf("%*sBitsPerSample: %d\n", __TRACE_LEVEL * 4, "", wave.BitsPerSample);
                    #endif

                    if ((wave.BitsPerSample != 8) && (wave.BitsPerSample != 16))
                        throw sf::exception(msc::FormatText("%d-bit samples are not supported.", wave.BitsPerSample));
                }

                Skip(Size);

                TRACE_UNINDENT();
                break;
            }

            // The Wave Sample chunk describes the minimum necessary information needed to allow a synthesis engine to use a WAVE chunk. (Optional)
            case FOURCC_WSMP:
            {
                ReadWaveSample(ch, wave.WaveSample);
                break;
            }

            // The Wave Data chunk contains the waveform data.
            case FOURCC_DATA:
            {
                TRACE_CHUNK(ch.Id, ch.Size);
                TRACE_INDENT();
                {
                    if (_Options.ReadSampleData)
                    {
                        wave.Data.resize(ch.Size);
                        Read(wave.Data.data(), (uint32_t) wave.Data.size());
                    }
                    else
                        SkipChunk(ch);
                }
                TRACE_UNINDENT();
                break;
            }

            // A LIST chunk contains an ordered sequence of subchunks.
            case FOURCC_LIST:
            {
                uint32_t ListType;

                if (ch.Size < sizeof(ListType))
                    throw sf::exception("Invalid LIST chunk size");

                Read(ListType);

                TRACE_LIST(ListType, ch.Size);
                TRACE_INDENT();

                ReadChunks(ch.Size - sizeof(ListType), ChunkHandler);

                TRACE_UNINDENT();
                break;
            }

            default:
            {
                if ((ch.Id & mmioFOURCC(0xFF, 0, 0, 0)) == mmioFOURCC('I', 0, 0, 0))
                {
                    HandleIxxx(ch.Id, ch.Size, wave.Properties);
                }
                else
                {
                    TRACE_CHUNK(ch.Id, ch.Size);

                    SkipChunk(ch);
                }
            }
        }

        return true;
    };

    ReadChunks(ch.Size - sizeof(ch.Id), ChunkHandler);

    wave.Name = rtrim(GetPropertyValue(wave.Properties, FOURCC_INAM));
}

/// <summary>
/// Reads a wave sample. (1.14.10 Wave Sample)
/// </summary>
void reader_t::ReadWaveSample(const riff::chunk_header_t & ch, wave_sample_t & ws)
{
    TRACE_CHUNK(ch.Id, ch.Size);
    TRACE_INDENT();

    uint32_t Size;

    if (ch.Size < 20)
        throw sf::exception("Invalid wave sample chunk");

    Read(Size);

    if ((Size < 20) || (Size > ch.Size))
        throw sf::exception("Invalid wave sample header size");

    #ifdef __DEEP_TRACE
    if (Size == 0)
        ::printf("%*sInvalid Size field\n", __TRACE_LEVEL * 4, "");
    #endif

    Read(ws.UnityNote);
    Read(ws.FineTune);
    Read(ws.Gain);
    Read(ws.Options);

    uint32_t LoopCount;

    Read(LoopCount);    // Specifies the number (count) of loop records that are contained in the wave sample chunk. One-shot sounds will have the LoopCount field set to 0.

    // Each loop requires at least a 16-byte record.
    if (LoopCount > (ch.Size - Size) / 16)
        throw sf::exception("Invalid wave sample loop count");

    ws.Loops.reserve(LoopCount);

    #ifdef __DEEP_TRACE
    ::printf("%*sUnityNote: %d, FineTune: %d, Gain: %d, Options: 0x%08X, Loops: %d\n", __TRACE_LEVEL * 4, "", ws.UnityNote, ws.FineTune, ws.Gain, ws.Options, LoopCount);
    #endif

    if (Size > 20)      // Size may be 0 in corrupt files.
        Skip(Size - 20);

    TRACE_INDENT();

    uint32_t Remaining = ch.Size - Size;

    while (LoopCount != 0)
    {
        uint32_t LoopType;
        uint32_t LoopStart;
        uint32_t LoopLength;

        Read(Size);

        if ((Size < 16) || (Size > Remaining))
            throw sf::exception("Invalid wave sample loop size");

        Remaining -= Size;

        #ifdef __DEEP_TRACE
        if (Size == 0)
            ::printf("%*sInvalid Size field\n", __TRACE_LEVEL * 4, "");
        #endif

        Read(LoopType);     // Specifies the loop type.
        Read(LoopStart);    // Specifies the start point of the loop in samples as an absolute offset from the beginning of the data in the 'data' chunk of the sample.
        Read(LoopLength);   // Specifies the length of the loop in samples.

        if (Size > 16)      // Size may be 0 in corrupt files.
            Skip(Size - 16);

        ws.Loops.push_back(wave_sample_loop_t(LoopType, LoopStart, LoopLength));

        #ifdef __DEEP_TRACE
        ::printf("%*sLoop Type: %d, Start: %6d, Length: %6d\n", __TRACE_LEVEL * 4, "", LoopType, LoopStart, LoopLength);
        #endif

        LoopCount--;
    }

    TRACE_UNINDENT();

    TRACE_UNINDENT();
}
