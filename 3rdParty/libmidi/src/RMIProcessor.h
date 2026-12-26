
/** $VER: RMIProcessor.h (2026.12.26) **/

#pragma once

#include "pch.h"

#include "MIDIProcessor.h"
#include "Exception.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace rmi
{
using namespace midi;

class processor_t : public midi::processor_t
{
public:
    static bool IsRMI(bytes_t const & data) noexcept;
    static bool Process(bytes_t const & data, container_t & container);

private:
};

}
