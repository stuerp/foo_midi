
/** $VER: CLAPPlayer.h (2026.12.26) P. Stuer - Wrapper for CLAP plugins **/

#pragma once

#include <CppCoreCheck/Warnings.h>
#pragma warning(disable: 5045 ALL_CPPCORECHECK_WARNINGS)

#include <unordered_set>

#include "Player.h"

#include "CLAPHost.h"
#include "CLAPEvents.h"

#pragma warning(disable: 4266) // A derived class did not override all overloads of a virtual function.
#pragma warning(disable: 4820) // x bytes padding added after data member

/// <summary>
/// Implements the CLAP player.
/// </summary>
class CLAPPlayer : public player_t
{
public:
    CLAPPlayer() noexcept;

    virtual ~CLAPPlayer();

    virtual uint32_t GetBlockSize() const noexcept override { return CLAP::BlockSize; } // 2 channels

private:
    #pragma region player_t

    virtual bool Startup() override;
    virtual void Shutdown() override;
    virtual void Render(audio_sample *, uint32_t) override;
    virtual bool Reset() override;

    virtual uint8_t GetPortCount() const noexcept override { return _countof(_AudioOuts); };

    virtual void SendEvent(uint32_t data) noexcept override { SendEvent(data, 0); }
    virtual void SendSysEx(const uint8_t * data, size_t size, uint32_t portNumber) override { SendSysEx(data, size, portNumber, 0); }

    virtual void SendEvent(uint32_t, uint32_t time) noexcept override;
    virtual void SendSysEx(const uint8_t * data, size_t size, uint32_t portNumber, uint32_t time) override;

    #pragma endregion

private:
    void DrainOutputEvents();

private:
    std::shared_ptr<CLAP::PlugIn> _PlugIn;

    fs::path _FilePath;
    uint32_t _Index = 0;

    CLAP::InputEvents _InEvents;
    CLAP::OutputEvents _OutEvents;

    std::unordered_set<clap_id> _GestureParams;

    void * _OutChannels[2] {};
    clap_audio_buffer_t _AudioOut {};
    clap_audio_buffer_t _AudioOuts[1] {};
};

#pragma warning(default: 4820) // x bytes padding added after data member
