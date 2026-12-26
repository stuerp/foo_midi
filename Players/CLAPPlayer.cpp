
/** $VER: CLAPPlayer.cpp (2026.12.26) P. Stuer - Wrapper for CLAP plugins **/

#include "pch.h"

#include "CLAPPlayer.h"
#include "CLAPPlugIn.h"

#include "Resource.h"
#include "Encoding.h"
#include "Exception.h"
#include "Log.h"

#pragma warning(disable: 4820) // x bytes padding added after data member

#pragma region player_t

CLAPPlayer::CLAPPlayer() noexcept : player_t(), _OutChannels { }, _AudioOut { }, _AudioOuts { }
{
}

CLAPPlayer::~CLAPPlayer()
{
    Shutdown();
}

bool CLAPPlayer::Startup()
{
    if (_IsStarted)
        return true;

    fb2k::inMainThreadSynchronous2([this]
    {
        if (_PlugIn != nullptr)
            return;

        _PlugIn = _CLAPHost.CreatePlugIn();

        if (_PlugIn == nullptr)
            throw pfc::exception("Failed to create CLAP plug-in");

        _PlugIn->Initialize();

        _PlugIn->Activate(_SampleRate);
    });

    if (!_PlugIn->Prefers64bitAudio())
    {
        _OutChannels[0] = new float[GetBlockSize()];
        _OutChannels[1] = new float[GetBlockSize()];

        _AudioOut.data32        = (float **) _OutChannels;
        _AudioOut.channel_count = _countof(_OutChannels);
    }
    else
    {
        _OutChannels[0] = new double[GetBlockSize()];
        _OutChannels[1] = new double[GetBlockSize()];

        _AudioOut.data64        = (double **) _OutChannels;
        _AudioOut.channel_count = _countof(_OutChannels);
    }

    _AudioOuts[0] = _AudioOut;

    if (!_PlugIn->StartProcessing())
        return false;

    _IsStarted = true;

    Configure(_MIDIFlavor, _FilterEffects);
    Reset();

    return true;
}

void CLAPPlayer::Shutdown()
{
    if (!_IsStarted)
        return;

    _IsStarted = false; // Prevent re-entry

    if (_PlugIn)
        _PlugIn->StopProcessing();

    for (auto * & Channel : _OutChannels)
    {
        delete[] Channel;
        Channel = nullptr;
    }

    // Add another reference to the plug-in pointer to prevent it from being destroyed prematurely and schedule a cleanup on the main thread.
    std::shared_ptr<CLAP::PlugIn> PlugIn(_PlugIn);

    auto Cleanup = [PlugIn]
    {
        PlugIn->Deactivate();

        PlugIn->Terminate();
    };

    fb2k::inMainThread(Cleanup);
}

void CLAPPlayer::Render(audio_sample * dstFrames, uint32_t dstCount)
{
    ::memset(dstFrames, 0, ((size_t) dstCount * _countof(_OutChannels)) * sizeof(audio_sample));

    try
    {
        const int64_t SteadyTimeNotAvailable = -1;

        clap_process_t Processor =
        {
            .steady_time         = SteadyTimeNotAvailable,
            .frames_count        = dstCount,
            .transport           = nullptr,
            .audio_inputs        = nullptr,
            .audio_outputs       = _AudioOuts,
            .audio_inputs_count  = 0,
            .audio_outputs_count = _countof(_AudioOuts),
            .in_events           = &_InEvents,
            .out_events          = &_OutEvents,
        };

        if (!_PlugIn->Process(Processor))
            return; // throw exception_io_data("CLAP plug-in event processing failed");

        // Drain the plug-in to host events (Gestures, param values/mods, etc.)
        DrainOutputEvents();

        if (_AudioOut.data32 != nullptr)
        {
            const float * _LChannel = (float *) _OutChannels[0];
            const float * _RChannel = (float *) _OutChannels[1];

            for (size_t j = 0; j < dstCount; ++j)
            {
                dstFrames[j * 2 + 0] = (audio_sample) _LChannel[j];
                dstFrames[j * 2 + 1] = (audio_sample) _RChannel[j];
            }
        }
        else
        {
            const double * _LChannel = (double *) _OutChannels[0];
            const double * _RChannel = (double *) _OutChannels[1];

            for (size_t j = 0; j < dstCount; ++j)
            {
                dstFrames[j * 2 + 0] = (audio_sample) _LChannel[j];
                dstFrames[j * 2 + 1] = (audio_sample) _RChannel[j];
            }
        }
    }
    catch (...) { }

    _InEvents.Clear();
    _OutEvents.Clear();
}

/// <summary>
/// Applies plug-in output events (gestures / param changes) to the host state.
/// </summary>
void CLAPPlayer::DrainOutputEvents()
{
    for (auto * Header : _OutEvents.Events)
    {
        if (Header == nullptr)
            continue;

        switch (Header->type)
        {
            case CLAP_EVENT_PARAM_GESTURE_BEGIN:
            {
                const auto * g = (const clap_event_param_gesture_t *) Header;

                _GestureParams.insert(g->param_id);
                break;
            }

            case CLAP_EVENT_PARAM_GESTURE_END:
            {
                const auto * g = (const clap_event_param_gesture_t *) Header;

                _GestureParams.erase(g->param_id);
                break;
            }

            case CLAP_EVENT_PARAM_VALUE:
            {
                const auto * v = (const clap_event_param_value_t *) Header;

                const clap_id ParamId = v->param_id;
                const double Value    = v->value;

                const bool FromGesture = (_GestureParams.find(ParamId) != _GestureParams.end());

                // Keep audio-thread work minimal; update UI / config on the main thread.
                fb2k::inMainThread([ParamId, Value, FromGesture]()
                {
                    Log.AtDebug().Write(STR_COMPONENT_BASENAME " CLAP param %u = %f (%s).", (unsigned) ParamId, Value, FromGesture ? "gesture" : "host/automation");

                    // TODO: mirror into your UI / CfgCLAPConfig / foobar metadb as needed.
                });
                break;
            }

            case CLAP_EVENT_PARAM_MOD:
            {
                const auto * m = (const clap_event_param_mod_t *) Header;

                Log.AtTrace().Write(STR_COMPONENT_BASENAME " CLAP param %u mod amount %f.", (unsigned) m->param_id, m->amount);
                break;
            }

            default:
                break;
        }
    }
}

/// <summary>
/// Resets the player.
/// </summary>
bool CLAPPlayer::Reset()
{
    assert(_countof(_AudioOuts) == 1);

    ResetPort(0, 0);

    return true;
}

void CLAPPlayer::SendEvent(uint32_t data, uint32_t time) noexcept
{
    auto Status     = (uint8_t) (data);
    auto Data1      = (uint8_t) (data >>  8);
    auto Data2      = (uint8_t) (data >> 16);
    auto PortNumber = (uint8_t) (data >> 24);

    Log.AtTrace().Write(STR_COMPONENT_BASENAME " is sending MIDI message %8u: %02X %02X %02X.", time, Status, Data1, Data2);

    _InEvents.Add(Status, Data1, Data2, PortNumber, time);
}

void CLAPPlayer::SendSysEx(const uint8_t * data, size_t size, uint32_t portNumber, uint32_t time)
{
#ifdef _DEBUG
    std::string Buffer; Buffer.resize((size * 3) + 1); // 3 characters + terminator

    char * p = Buffer.data();

    for (size_t i = 0; i < size; ++i)
    {
        ::sprintf_s(p, 4, "%02X ", data[i]);
        p += 3;
    }

    Log.AtTrace().Write(STR_COMPONENT_BASENAME " is sending MIDI SysEx message %8u: %s.", time, Buffer.c_str());
#endif

    _InEvents.Add(data, (uint32_t) size, (uint16_t) portNumber, time);
};
