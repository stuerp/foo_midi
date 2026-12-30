
/** $VER: CLAPEvents.cpp (2026.12.26) P. Stuer **/

#include "pch.h"

#include "CLAPEvents.h"
#include "Log.h"

namespace CLAP
{

namespace
{

void SortEvents(std::vector<const clap_event_header *> & events)
{
    std::stable_sort(events.begin(), events.end(), [](const clap_event_header_t * a, const clap_event_header_t * b)
    {
        return a->time < b->time;
    });
}

}

/// <summary>
/// Creates a new instance.
/// </summary>
InputEvents::InputEvents()
{
    this->ctx = this;

    // Returns the number of events in the list
    this->size = [](const clap_input_events_t * self) -> uint32_t
    {
        const auto * This = (const InputEvents *) self->ctx;

        return (uint32_t) This->Events.size();
    };

    // Gets an event from the list.
    this->get = [](const clap_input_events_t * self, uint32_t index) -> const clap_event_header *
    {
        const auto * This = (const InputEvents *) self->ctx;

        return (index < This->Events.size()) ? This->Events[index] : nullptr;
    };
}

/// <summary>
/// Destroy this instance.
/// </summary>
InputEvents::~InputEvents()
{
    Clear();
}

/// <summary>
/// Frees all owned events.
/// </summary>
void InputEvents::Clear()
{
    for (auto * Header : Events)
    {
        if (Header == nullptr)
            continue;

        if (Header->type == CLAP_EVENT_MIDI_SYSEX)
        {
            auto * evt = (clap_event_midi_sysex_t *) Header;

            if (evt->buffer != nullptr)
                std::free((void *) evt->buffer);
        }

        std::free((void *) Header);
    }

    Events.clear();
}

/// <summary>
/// Adds a MIDI message.
/// </summary>
void InputEvents::Add(uint8_t status, uint8_t data1, uint8_t data2, uint16_t portNumber, uint32_t time)
{
    // Clunky in C++ but otherwise the Address Sanitizer goes nuts.
    auto evt = (clap_event_midi_t *) std::malloc(sizeof(clap_event_midi_t));

    if (evt == nullptr)
    {
        Log.AtWarn().Write(STR_COMPONENT_BASENAME " failed to allocate CLAP MIDI event.");
        return;
    }

    evt->header.size     = sizeof(clap_event_midi_t);
    evt->header.time     = time;
    evt->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    evt->header.type     = CLAP_EVENT_MIDI;
    evt->header.flags    = 0;

    evt->port_index = portNumber;
    evt->data[0] = status;
    evt->data[1] = data1;
    evt->data[2] = data2;

    Events.push_back((clap_event_header_t *) evt);
    SortEvents(Events);
}

/// <summary>
/// Adds a SysEx message.
/// </summary>
void InputEvents::Add(const uint8_t * data, uint32_t size_, uint16_t portNumber, uint32_t time)
{
    // Clunky in C++ but otherwise the Address Sanitizer goes nuts.
    auto evt = (clap_event_midi_sysex_t *) std::malloc(sizeof(clap_event_midi_sysex_t));

    if (evt == nullptr)
    {
        Log.AtWarn().Write(STR_COMPONENT_BASENAME " failed to allocate CLAP SysEx event.");
        return;
    }

    uint8_t * buffer = nullptr;

    if ((data != nullptr) && (size_ != 0))
    {
        buffer = (uint8_t *) std::malloc(size_);

        if (buffer == nullptr)
        {
            std::free(evt);
            Log.AtWarn().Write(STR_COMPONENT_BASENAME " failed to allocate CLAP SysEx buffer.");
            return;
        }

        ::memcpy(buffer, data, size_);
    }

    evt->header.size     = sizeof(clap_event_midi_sysex_t);
    evt->header.time     = time;
    evt->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    evt->header.type     = CLAP_EVENT_MIDI_SYSEX;
    evt->header.flags    = 0;

    evt->port_index = portNumber;
    evt->buffer = buffer;
    evt->size   = size_;

    Events.push_back((clap_event_header_t *) evt);
    SortEvents(Events);
}

/// <summary>
/// Adds a parameter gesture begin or end event.
/// </summary>
void InputEvents::AddGesture(clap_id paramId, uint32_t time, bool isBegin)
{
    auto evt = (clap_event_param_gesture_t *) std::malloc(sizeof(clap_event_param_gesture_t));

    if (evt == nullptr)
    {
        Log.AtWarn().Write(STR_COMPONENT_BASENAME " failed to allocate CLAP param gesture event.");
        return;
    }

    evt->header.size     = sizeof(clap_event_param_gesture_t);
    evt->header.time     = time;
    evt->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    evt->header.type     = (uint16_t) (isBegin ? CLAP_EVENT_PARAM_GESTURE_BEGIN : CLAP_EVENT_PARAM_GESTURE_END);
    evt->header.flags    = 0;

    evt->param_id = paramId;

    Events.push_back((clap_event_header_t *) evt);
    SortEvents(Events);
}

/// <summary>
/// Adds a parameter value event.
/// </summary>
void InputEvents::AddParamValue(clap_id paramId, double value, uint32_t time)
{
    auto evt = (clap_event_param_value_t *) std::malloc(sizeof(clap_event_param_value_t));

    if (evt == nullptr)
    {
        Log.AtWarn().Write(STR_COMPONENT_BASENAME " failed to allocate CLAP param value event.");
        return;
    }

    evt->header.size     = sizeof(clap_event_param_value_t);
    evt->header.time     = time;
    evt->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    evt->header.type     = CLAP_EVENT_PARAM_VALUE;
    evt->header.flags    = 0;

    evt->param_id   = paramId;
    evt->cookie     = nullptr;
    evt->note_id    = -1;
    evt->port_index = -1;
    evt->channel    = -1;
    evt->key        = -1;
    evt->value      = value;

    Events.push_back((clap_event_header_t *) evt);
    SortEvents(Events);
}

/// <summary>
/// Adds a parameter modulation event.
/// </summary>
void InputEvents::AddParamMod(clap_id paramId, double amount, uint32_t time)
{
    auto evt = (clap_event_param_mod_t *) std::malloc(sizeof(clap_event_param_mod_t));

    if (evt == nullptr)
    {
        Log.AtWarn().Write(STR_COMPONENT_BASENAME " failed to allocate CLAP param mod event.");
        return;
    }

    evt->header.size     = sizeof(clap_event_param_mod_t);
    evt->header.time     = time;
    evt->header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    evt->header.type     = CLAP_EVENT_PARAM_MOD;
    evt->header.flags    = 0;

    evt->param_id   = paramId;
    evt->cookie     = nullptr;
    evt->note_id    = -1;
    evt->port_index = -1;
    evt->channel    = -1;
    evt->key        = -1;
    evt->amount     = amount;

    Events.push_back((clap_event_header_t *) evt);
    SortEvents(Events);
}

/// <summary>
/// Creates a new instance.
/// </summary>
OutputEvents::OutputEvents()
{
    this->ctx = this;

    // Receives events from the plug-in. Return false if the event could not be pushed.
    this->try_push = [](const clap_output_events_t * list, const clap_event_header_t * event) -> bool
    {
        if ((list == nullptr) || (event == nullptr) || (event->size < sizeof(clap_event_header_t)))
            return false;

        auto * This = (OutputEvents *) list->ctx;

        if (This == nullptr)
            return false;

        // Own a copy so the plug-in's pointer need not outlive this call.
        auto * Copy = (clap_event_header_t *) std::malloc(event->size);

        if (Copy == nullptr)
            return false;

        ::memcpy(Copy, event, event->size);

        if (Copy->type == CLAP_EVENT_MIDI_SYSEX)
        {
            auto * sx = (clap_event_midi_sysex_t *) Copy;

            if ((sx->buffer != nullptr) && (sx->size != 0))
            {
                auto * buffer = (uint8_t *) std::malloc(sx->size);

                if (buffer == nullptr)
                {
                    std::free(Copy);
                    return false;
                }

                ::memcpy(buffer, sx->buffer, sx->size);
                sx->buffer = buffer;
            }
            else
            {
                sx->buffer = nullptr;
                sx->size = 0;
            }
        }

        This->Events.push_back(Copy);

        switch (event->type)
        {
            case CLAP_EVENT_NOTE_ON:
            case CLAP_EVENT_NOTE_OFF:
            case CLAP_EVENT_NOTE_CHOKE:
            case CLAP_EVENT_NOTE_END:
            case CLAP_EVENT_NOTE_EXPRESSION:
            case CLAP_EVENT_TRANSPORT:
            {
                Log.AtTrace().Write(STR_COMPONENT_BASENAME " received event %u.", event->type);
                break;
            }

            case CLAP_EVENT_PARAM_GESTURE_BEGIN:
            case CLAP_EVENT_PARAM_GESTURE_END:
            {
                const auto * g = (const clap_event_param_gesture_t *) event;

                Log.AtTrace().Write(STR_COMPONENT_BASENAME " received param gesture %s for param %u at %u.", (event->type == CLAP_EVENT_PARAM_GESTURE_BEGIN) ? "begin" : "end", (unsigned) g->param_id, event->time);
                break;
            }

            case CLAP_EVENT_PARAM_VALUE:
            {
                const auto * v = (const clap_event_param_value_t *) event;

                Log.AtTrace().Write(STR_COMPONENT_BASENAME " received param value %u = %f at %u.", (unsigned) v->param_id, v->value, event->time); 
                break;
            }

            case CLAP_EVENT_PARAM_MOD:
            {
                const auto * m = (const clap_event_param_mod_t *) event;

                Log.AtTrace().Write(STR_COMPONENT_BASENAME " received param mod %u amount %f at %u.", (unsigned) m->param_id, m->amount, event->time);
                break;
            }

            case CLAP_EVENT_MIDI:
            {
                const auto * me = (const clap_event_midi_t *) event;

                Log.AtTrace().Write(STR_COMPONENT_BASENAME " received MIDI message %u: %02X %02X %02X.", me->port_index, me->data[0], me->data[1], me->data[2]);
                break;
            }

            case CLAP_EVENT_MIDI_SYSEX:
            {
                const auto * sx = (const clap_event_midi_sysex_t *) event;

                std::string Buffer;

                Buffer.resize(((size_t) sx->size * 3) + 1);

                for (size_t i = 0; i < sx->size; ++i)
                    ::sprintf_s(Buffer.data() + (i * 3), 4, "%02X ", sx->buffer[i]);

                Log.AtTrace().Write(STR_COMPONENT_BASENAME " received MIDI SysEx message %s.", Buffer.c_str());
                break;
            }

            case CLAP_EVENT_MIDI2:
            {
                Log.AtTrace().Write(STR_COMPONENT_BASENAME " received MIDI 2 message.");
                break;
            }

            default:
            {
                Log.AtWarn().Write(STR_COMPONENT_BASENAME " received unsupported CLAP event %d.", event->type);
                break;
            }
        }
    
        return true;
    };
}

/// <summary>
/// Destroy this instance.
/// </summary>
OutputEvents::~OutputEvents()
{
    Clear();
}

/// <summary>
/// Frees all owned output events.
/// </summary>
void OutputEvents::Clear()
{
    for (auto * Header : Events)
    {
        if (Header == nullptr)
            continue;

        if (Header->type == CLAP_EVENT_MIDI_SYSEX)
        {
            auto * evt = (clap_event_midi_sysex_t *) Header;

            if (evt->buffer != nullptr)
                std::free((void *) evt->buffer);
        }

        std::free(Header);
    }

    Events.clear();
}

}
