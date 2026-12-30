
/** $VER: RIFFWriter.cpp (2026.12.30) P. Stuer **/

#include "pch.h"

#include "RIFFWriter.h"
#include "Exception.h"

namespace riff
{

bool writer_t::Open(msc::stream_t * stream, Options options)
{
    if (stream == nullptr)
        throw exception("Invalid RIFF output stream");

    if (_Stream != nullptr)
        throw exception("RIFF output stream is already open");

    _Stream = stream;
    _Options = options;

    return true;
}

void writer_t::Close()
{
    if (_Stream != nullptr)
    {
        auto Stream = _Stream;

        _Stream = nullptr;

        Stream->Close();
    }
}

}
