
/** $VER: RMIProcessor.cpp (2026.12.26) **/

#include "pch.h"

#include "RMIProcessor.h"
#include "SMFProcessor.h"

#include <map>

namespace rmi
{

// Bank-offset logic
// Scenario	                        Required behavior
// SF2 without DBNK                 Offset 1
// SF2 with DBNK = 0                Offset 0
// SF2 with DBNK = 1                Offset 1
// SF2 with DBNK = 5                Offset 5
// SF2 with DBNK = 127              Offset 127
// SF2 with DBNK = 128              Ignore, default 1
// SF2 with invalid DBNK length     Ignore, default 1
// DLS with valid DBNK              Explicit offset
// DLS without DBNK                 Heuristic
// No embedded SoundFont            Offset 0

static const std::map<const std::string, const std::string> RIFFToTagMap =
{
    { "IALB", "album" },
    { "IARL", "archival_location" },
    { "IART", "artist" },
    { "ITRK", "tracknumber" },
    { "ICMS", "commissioned" },
    { "ICMP", "composer" },
    { "ICMT", "comment" },
    { "ICOP", "copyright" },
    { "ICRD", "creation_date" },
    { "IENC", "encoding" },
    { "IENG", "engineer" },
    { "IGNR", "genre" },
    { "IKEY", "keywords" },
    { "IMED", "medium" },
    { "INAM", "title" },
    { "IPRD", "product" },
    { "ISBJ", "subject" },
    { "ISFT", "software" },
    { "ISRC", "source" },
    { "ISRF", "source_form" },
    { "ITCH", "technician" }
};

static inline uint32_t ToInt32LE(const uint8_t * data)
{
    return (uint32_t) data[0] | ((uint32_t) data[1] << 8) | ((uint32_t) data[2] << 16) | ((uint32_t) data[3] << 24);
}

static inline uint32_t ToInt32LE(bytes_t::const_iterator data)
{
    return (uint32_t) data[0] | ((uint32_t) data[1] << 8) | ((uint32_t) data[2] << 16) | ((uint32_t) data[3] << 24);
}

static bool ProcessList(iterator_t data, ptrdiff_t size, container_t & container, metadata_table_t & MetaData, bool & HasBankOffset);
static bool GetCodePage(iterator_t data, ptrdiff_t size, uint32_t & codePage);
static bool ValidateChunks(iterator_t data, ptrdiff_t size) noexcept;

/// <summary>
/// Returns true if the data contains a RIFF file.
/// </summary>
bool processor_t::IsRMI(bytes_t const & data) noexcept
{
    if (data.size() < 20)
        return false;

    if (::memcmp(data.data(), "RIFF", 4) != 0)
        return false;

    uint32_t Size = ToInt32LE(&data[4]);

    if ((Size < 12) || (data.size() < (size_t) Size + 8))
        return false;

    if (::memcmp(&data[8], "RMID", 4) != 0 || ::memcmp(&data[12], "data", 4) != 0)
        return false;

    uint32_t DataSize = ToInt32LE(&data[16]);

    if ((DataSize < 18) || (data.size() < (uint64_t) DataSize + 20) || ((uint64_t) DataSize + 12 + (DataSize & 1) > Size))
        return false;

    bytes_t Data(data.begin() + 20, data.begin() + 20 + 18);

    return smf::processor_t::IsSMF(Data);
}

/// <summary>
/// Processes the data as an RIFF file and returns an intialized container.
/// </summary>
bool processor_t::Process(bytes_t const & data, container_t & container)
{
    container.FileFormat = FileFormat::RMI;

    bool HasDataChunk = false;
    bool HasINFOChunk = false;
    bool IsDLS = false;
    bool HasSoundFont = false;
    bool HasBankOffset = false;

    // An embedded bank defaults to offset 1 unless DBNK specifies otherwise.
    container.BankOffset = 1;

    metadata_table_t MetaData;

    uint32_t Size = ToInt32LE(&data[4]);

    if ((Size < 8) || (data.size() < (size_t) Size + 8))
        throw midi::exception("Insufficient RIFF data");

    const auto Tail = data.begin() + (ptrdiff_t) (8 + Size);

    auto it = data.begin() + 12; // Skip past "RIFF" <size> "RMID".

    while (it < Tail)
    {
        if (Tail - it < 8)
            break; // throw midi::exception("Insufficient RIFF data"); // 02 - Rock.rmi is malformed.

        const ptrdiff_t Remaining = Tail - it;

        if (Remaining < 8)
            break;

        const uint32_t ChunkSize = ToInt32LE(it + 4);

        if (ChunkSize > (uint64_t) (Remaining - 8))
            throw midi::exception("Insufficient RIFF data");

        const std::string ChunkId(it, it + 4);

        // Is it a "data" chunk?
        if (ChunkId == "data")
        {
            if (HasDataChunk)
                throw midi::exception("Multiple RIFF data chunks found");

            bytes_t Data(it + 8, it + 8 + ChunkSize);

            if (!smf::processor_t::Process(Data, container))
                return false;

            HasDataChunk = true;
        }
        else
        // Is it a "DISP" chunk?
        if (ChunkId == "DISP")
        {
            if (ChunkSize >= 4)
            {
                const uint32_t Type = ToInt32LE(it + 8);

                if (Type == CF_TEXT)
                {
                    std::string DisplayName(it + 12, it + 12 + (ChunkSize - 4));

                    MetaData.AddItem(metadata_item_t(0, "display_name", DisplayName.c_str()));
                }
            }
        }
        else
        // Is it a "LIST" chunk?
        if (ChunkId == "LIST")
        {
            if (ChunkSize >= 4)
            {
                // Is it a "INFO" chunk?
                if ((::memcmp(&it[8], "INFO", 4) == 0) && !HasINFOChunk)
                    HasINFOChunk = ProcessList(it + 12, ChunkSize - 4, container, MetaData, HasBankOffset);
            }
        }
        else
        // Is it a "RIFF" chunk? According to the standard this should not be possible but it is how embedded soundfonts are implemented. Sloppy design...
        if (ChunkId == "RIFF")
        {
            if (ChunkSize >= 4)
            {
                const auto ChunkTail = it + 8 + ChunkSize;

                const bool IsDLSBank = (::memcmp(&it[8], "DLS ", 4) == 0);

                if (IsDLSBank || (::memcmp(&it[8], "sfbk", 4) == 0) || (::memcmp(&it[8], "sfpk", 4) == 0))
                {
                    bytes_t Data(it, ChunkTail);

                    container.SoundFont = Data;
                    HasSoundFont = true;
                    IsDLS = IsDLSBank;
                }
            }
        }
#ifdef _DEBUG
        else
        {
            ::OutputDebugStringW(msc::FormatText(L"Unknown chunk \"%s\", %zu bytes\n", ChunkId.c_str(), ChunkSize).c_str());
        }
#endif
        it += (ptrdiff_t) 8 + ChunkSize;

        if (ChunkSize & 1)
        {
            if (it == Tail)
                throw midi::exception("Missing RIFF padding byte");

            ++it;
        }
    }

    // Without an embedded sound bank, DBNK must be ignored.
    if (!HasSoundFont)
        container.BankOffset = 0;
    else

    // For legacy DLS without DBNK, detect the offset from bank select messages.
    // Condition                                                        Bank offset
    // Embedded SF2, no DBNK                                            1
    // Embedded SF2, valid DBNK                                         DBNK value
    // Embedded DLS, valid DBNK                                         DBNK value
    // Embedded DLS, no DBNK, CC0 selects a bank other than 0 or 127    1
    // Embedded DLS, no DBNK, no such CC0                               0
    // No embedded sound bank                                           0
    if (IsDLS && !HasBankOffset)
    {
        container.BankOffset = 0;

        for (const auto & Track : container)
        {
            for (const auto & Event : Track)
            {
                if ((Event.Type == event_t::ControlChange) && (Event.Data[0] == midi::BankSelect) && (Event.Data[1] != 0) && (Event.Data[1] != 127))
                {
                    container.BankOffset = 1;
                    break;
                }
            }

            if (container.BankOffset == 1)
                break;
        }
    }

    container.SetExtraMetaData(MetaData);

    return true;
}

/// <summary>
/// Processes a RIFF LIST chunk and update the metadata with it.
/// </summary>
bool ProcessList(iterator_t data, ptrdiff_t chunkSize, container_t & container, metadata_table_t & MetaData, bool & HasBankOffset)
{
    if (!ValidateChunks(data, chunkSize))
        return false;

    // Determine which code page to use before we encounter any text chunks.
    uint32_t CodePage = ~0u;

    GetCodePage(data, chunkSize, CodePage);

    // Process all chunks in the list.
    bool FoundIALBChunk = false;
    std::string ProductName;

    const auto Tail = data + chunkSize;

    while (data < Tail)
    {
        if (Tail - data < 8)
            return false;

        const ptrdiff_t ChunkSize = (ptrdiff_t) ToInt32LE(data + 4);

        if ((Tail - data) < ((ptrdiff_t) 8 + ChunkSize))
            return false;

        const std::string ChunkId(data, data + 4);
        const auto ChunkData = data + 8;

        if (ChunkSize == 0)
        {
            // Discard empty INFO chunks.
        }
        else
        if (ChunkId == "IENC")
        {
            // Already processed.
        }
        else
        if (ChunkId == "MENC")
        {
            auto TextSize = (ptrdiff_t) ChunkSize;

            while ((TextSize > 0) && ChunkData[TextSize - 1] == 0)
                --TextSize;

            std::string Encoding(ChunkData, ChunkData + TextSize);

            if (!Encoding.empty())
                MetaData.AddItem(metadata_item_t(0, "midi_text_encoding", Encoding.c_str()));
        }
        else
        if (ChunkId == "IPIC")
        {
            container.SetArtwork(bytes_t(ChunkData, ChunkData + ChunkSize));
        }
        else
        if (ChunkId == "DBNK")
        {
            if (ChunkSize == 2)
            {
                const uint32_t BankOffset = (uint32_t) ChunkData[0] | ((uint32_t) ChunkData[1] << 8);

                if (BankOffset <= 127)
                {
                    container.BankOffset = (int) BankOffset;
                    HasBankOffset = true;
                }
            }
        }
        else
        {
            const auto Item = RIFFToTagMap.find(ChunkId);

            // Unknown INFO chunks may be binary and must not be treated as text.
            if (Item != RIFFToTagMap.end())
            {
                auto TextSize = (ptrdiff_t) ChunkSize;

                while (TextSize > 0 && ChunkData[TextSize - 1] == 0)
                    --TextSize;

                std::string Text;

                if ((CodePage != ~0u) && (TextSize > 0))
                    Text = msc::CodePageToUTF8(CodePage, (const char *) &ChunkData[0], (size_t) TextSize);
                else
                    Text.assign(ChunkData, ChunkData + TextSize);

                if (ChunkId == "IALB")
                    FoundIALBChunk = true;

                if (ChunkId == "IPRD")
                    ProductName = Text;

                MetaData.AddItem(metadata_item_t(0, Item->second.c_str(), Text.c_str()));
            }
        }

        data += (ptrdiff_t) 8 + ChunkSize;

        if ((ChunkSize & 1) && (data < Tail))
            ++data;
    }

    // Use the product name also as album name if no IALB chunk was found in the INFO list.
    if (!FoundIALBChunk && !ProductName.empty())
        MetaData.AddItem(metadata_item_t(0, "album", ProductName.c_str()));

    return true;
}

/// <summary>
/// Gets the code page from the IENC chunk, if present.
/// </summary>
bool GetCodePage(iterator_t data, ptrdiff_t chunkSize, uint32_t & codePage)
{
    if (!ValidateChunks(data, chunkSize))
        return false;

    const auto Tail = data + chunkSize;

    while (data < Tail)
    {
        if (Tail - data < 8)
            return false;

        const ptrdiff_t ChunkSize = (ptrdiff_t) ToInt32LE(data + 4);

        if ((Tail - data) < (ptrdiff_t) (8 + ChunkSize))
            return false;

        const std::string ChunkId(data, data + 4);
        const auto ChunkData = data + 8;

        if (ChunkId == "IENC")
        {
            auto TextSize = (ptrdiff_t) ChunkSize;

            while ((TextSize > 0) && ChunkData[TextSize - 1] == 0)
                --TextSize;

            std::string Encoding(ChunkData, ChunkData + TextSize);

            msc::GetCodePageFromEncoding(Encoding, codePage);

            return true;
        }

        data += (ptrdiff_t) 8 + ChunkSize;

        if ((ChunkSize & 1) && (data < Tail))
            ++data;
    }

    return false;
}

/// <summary>
/// Validate the chunks.
/// </summary>
static bool ValidateChunks(iterator_t data, ptrdiff_t size) noexcept
{
    const auto Tail = data + size;

    while (data < Tail)
    {
        const ptrdiff_t Remaining = Tail - data;

        if (Remaining < 8)
            return false;

        const uint32_t ChunkSize = ToInt32LE(data + 4);

        if (ChunkSize > (uint64_t) (Remaining - 8))
            return false;

        data += 8 + (ptrdiff_t) ChunkSize;

        if (ChunkSize & 1)
        {
            if (data == Tail)
                return false;

            ++data;
        }
    }

    return data == Tail;
}

}
