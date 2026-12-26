
/** $VER: SMFProcessor.h (2026.12.26) **/

#pragma once

#include "pch.h"

#include "MIDIProcessor.h"
#include "Exception.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace smf
{
using namespace midi;

class processor_t : public midi::processor_t
{
public:
    static bool IsSMF(bytes_t const & data) noexcept;
    static bool Process(bytes_t const & data, container_t & container);
    static bool ProcessTrack(iterator_t & data, iterator_t tail, container_t & container);

private:
};

}
