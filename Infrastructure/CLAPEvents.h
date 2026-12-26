
/** $VER: CLAPEvents.h (2026.12.26) P. Stuer **/

#pragma once

#include <CppCoreCheck/Warnings.h>
#pragma warning(disable: 5045 ALL_CPPCORECHECK_WARNINGS)

#include <vector>

#include <clap/clap.h>

#include "Resource.h"
#include "Encoding.h"

namespace CLAP
{

/// <summary>
/// Implements an input event list for the CLAP plug-in.
/// </summary>
struct InputEvents : clap_input_events
{
public:
    InputEvents();
    ~InputEvents();

    void Add(uint8_t status, uint8_t data1, uint8_t data2, uint16_t portNumber, uint32_t time);
    void Add(const uint8_t * data, uint32_t size_, uint16_t portNumber, uint32_t time);

    void AddGesture(clap_id paramId, uint32_t time, bool isBegin);
    void AddParamValue(clap_id paramId, double value, uint32_t time);
    void AddParamMod(clap_id paramId, double amount, uint32_t time);

    void Clear();

public:
    std::vector<const clap_event_header *> Events;
};

/// <summary>
/// Implements an output event list for the CLAP plug-in.
/// </summary>
struct OutputEvents : clap_output_events
{
public:
    OutputEvents();
    ~OutputEvents();

    void Clear();

public:
    // Owned with malloc/free (variable-size CLAP events; not unique_ptr/new).
    std::vector<clap_event_header_t *> Events;
};

}
