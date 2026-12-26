
/** $VER: MIDIProcessor.cpp (2026.12.26) **/

#include "pch.h"

#include "MIDIProcessor.h"
#include "MIDIContainer.h"
#include "MIDI.h"

#include "HMIProcessor.h"
#include "HMPProcessor.h"
#include "RCPProcessor.h"
#include "RMIProcessor.h"
#include "SMFProcessor.h"

#include <filesystem>

namespace midi
{

processor_options_t processor_t::_Options;

const uint8_t processor_t::MIDIEventEndOfTrack[2] = { StatusCode::MetaData, MetaDataType::EndOfTrack };
const uint8_t processor_t::LoopBeginMarker[11]    = { StatusCode::MetaData, MetaDataType::Marker, 'l', 'o', 'o', 'p', 'S', 't', 'a', 'r', 't' };
const uint8_t processor_t::LoopEndMarker[9]       = { StatusCode::MetaData, MetaDataType::Marker, 'l', 'o', 'o', 'p', 'E', 'n', 'd' };

/// <summary>
/// Processes a stream of bytes.
/// </summary>
bool processor_t::Process(bytes_t const & data, const wchar_t * filePath, container_t & container, const processor_options_t & options)
{
    _Options = options;

    std::wstring FileExtension;

    if (filePath != nullptr)
    {
        std::filesystem::path FilePath(filePath);

        FileExtension = FilePath.extension().wstring();

        if (!FileExtension.empty() && FileExtension[0] == L'.')
            FileExtension = FileExtension.substr(1);
    }

    if (smf::processor_t::IsSMF(data))
        return smf::processor_t::Process(data, container);

    // .RMI
    if (rmi::processor_t::IsRMI(data))
        return rmi::processor_t::Process(data, container);

    // .XMI, .XFM
    if (IsXMI(data))
        return ProcessXMI(data, container);

    if (IsMDS(data))
        return ProcessMDS(data, container);

    if (hmp::processor_t::IsHMP(data))
        return hmp::processor_t::Process(data, container);

    if (hmi::processor_t::IsHMI(data))
        return hmi::processor_t::Process(data, container);

    if (IsMUS(data))
        return ProcessMUS(data, container);

    if (IsLDS(data, FileExtension))
        return ProcessLDS(data, container);

    if (IsGMF(data))
        return ProcessGMF(data, container);

    if (rcp::processor_t::IsRCP(data, FileExtension))
        return rcp::processor_t::Process(data, filePath, container);

    if (IsXMF(data))
        return ProcessXMF(data, container);

    // .MMF
    if (IsMMF(data))
        return ProcessMMF(data, container);

    // .MMD
   if (IsMMD(data, FileExtension))
        return ProcessMMD(data, filePath, container);

    // .MIDI2
   if (IsMIDI2(data))
        return ProcessMIDI2(data, container);

#ifdef _DEBUG
    // .TST
    if (IsTST(data, FileExtension))
        return ProcessTST(data, container);
#endif
    if (IsSYX(data))
        return ProcessSYX(data, container);

    return false;
}

/// <summary>
/// Returns true if the data represents a SysEx message.
/// </summary>
bool processor_t::IsSYX(bytes_t const & data) noexcept
{
    if (data.size() < 2)
        return false;

    if (data[0] != StatusCode::SysEx || data[data.size() - 1] != StatusCode::SysExEnd)
        return false;

    return true;
}

/// <summary>
/// Processes a byte stream containing 1 or more SysEx messages.
/// </summary>
bool processor_t::ProcessSYX(bytes_t const & data, container_t & container)
{
    container.FileFormat = FileFormat::SYX;

    const size_t Size = data.size();

    size_t Index = 0;

    container.Initialize(0, 1);

    track_t Track;

    while (Index < Size)
    {
        size_t MessageLength = 1;

        if (data[Index] != StatusCode::SysEx)
            return false;

        while (data[Index + MessageLength++] != StatusCode::SysExEnd);

        Track.AddEvent(event_t(0, event_t::Extended, 0, &data[Index], MessageLength));

        Index += MessageLength;
    }

    container.AddTrack(Track);

    return true;
}

/// <summary>
/// Decodes a variable-length quantity.
/// </summary>
int32_t processor_t::DecodeVariableLengthQuantity(iterator_t & it, const iterator_t & end) noexcept
{
    uint32_t Quantity = 0;

    for (uint32_t i = 0; i < 4; ++i)
    {
        if (it == end)
            return -1;

        const uint8_t Byte = *it++;

        Quantity = (Quantity << 7) | (Byte & 0x7F);

        if ((Byte & 0x80) == 0)
            return (int32_t) Quantity;
    }

    return -1;
}

/// <summary>
/// Decodes a MIDI variable-length quantity.
/// </summary>
bool processor_t::DecodeMIDIVariableLengthQuantity(iterator_t & it, const iterator_t & end, uint32_t & value) noexcept
{
    value = 0;

    for (uint32_t Count = 0; Count < 4; ++Count)
    {
        if (it == end)
            return false;

        const uint8_t Byte = *it++;

        if (value > (0x0FFFFFFFu >> 7))
            return false;

        value = (value << 7) | (Byte & 0x7Fu);

        if ((Byte & 0x80u) == 0)
            return true;
    }

    return false;
}

}
