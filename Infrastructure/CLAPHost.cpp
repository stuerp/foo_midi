
/** $VER: CLAPHost.cpp (2026.12.26) P. Stuer - Implements a CLAP host **/

#include "pch.h"

#include "Configuration.h"
#include "Resource.h"
#include "Support.h"
#include "Log.h"

#include "CLAPHost.h"
#include "CLAPEvents.h"
#include "CLAPWindow.h"

#include "CriticalSection.h"

namespace CLAP
{
static critical_section_t _CriticalSection;

Host::Host() noexcept
{
    clap_version  = CLAP_VERSION;
    host_data     = this;

    name          = STR_COMPONENT_BASENAME;
    vendor        = STR_COMPONENT_COMPANY_NAME;
    url           = STR_COMPONENT_URL;
    version       = STR_COMPONENT_VERSION;

    get_extension = [](const clap_host * self, const char * extensionId) -> const void *
    {
        if (::strcmp(extensionId, CLAP_EXT_AUDIO_PORTS) == 0)
            return &GetAudioPortsExtension;

        if (::strcmp(extensionId, CLAP_EXT_AUDIO_PORTS_CONFIG) == 0)
            return &GetAudioPortsConfigExtension;

        if ((::strcmp(extensionId, CLAP_EXT_CONTEXT_MENU) == 0) || (::strcmp(extensionId, CLAP_EXT_CONTEXT_MENU_COMPAT) == 0))
            return &GetContextMenuExtension;

        if (::strcmp(extensionId, CLAP_EXT_GUI) == 0)
            return &GetGUIExtension;

        if (::strcmp(extensionId, CLAP_EXT_LATENCY) == 0)
            return &GetLatencyExtension;

        if (::strcmp(extensionId, CLAP_EXT_LOG) == 0)
            return &GetLogExtension;

        if (::strcmp(extensionId, CLAP_EXT_NOTE_NAME) == 0)
            return &GetNoteNameExtension;

        if (::strcmp(extensionId, CLAP_EXT_NOTE_PORTS) == 0)
            return &GetNotePortsExtension;

        if (::strcmp(extensionId, CLAP_EXT_PARAMS) == 0)
            return &GetParamsExtension;

        if (::strcmp(extensionId, CLAP_EXT_POSIX_FD_SUPPORT) == 0)
            return &GetPOSIXFDSupportExtension;

        if (::strcmp(extensionId, CLAP_EXT_STATE) == 0)
            return &GetStateExtension;

        if (::strcmp(extensionId, CLAP_EXT_THREAD_CHECK) == 0)
            return &GetThreadCheckExtension;

        if (::strcmp(extensionId, CLAP_EXT_THREAD_POOL) == 0)
            return &GetThreadPoolExtension;

        if (::strcmp(extensionId, CLAP_EXT_TIMER_SUPPORT) == 0)
            return &GetTimerSupportExtension;

        if (::strcmp(extensionId, CLAP_EXT_VOICE_INFO) == 0)
            return &GetVoiceInfoExtension;

        Log.AtDebug().Write(STR_COMPONENT_BASENAME " CLAP plug-in requests unsupported extension \"%s\".", extensionId);

        return nullptr;
    };

    // Handles a request to deactivate and reactivate the plug-in.
    // TODO: Schedule a real deactivate/reactivate on the audio engine side.
    request_restart = [](const clap_host * self)
    {
        Log.AtTrace().Write(STR_COMPONENT_BASENAME " CLAP Host received request to deactivate and restart the plug-in.");
    };

    // Handles a request to activate and start processing the plug-in.
    // TODO: Schedule activation/processing on the audio engine side.
    request_process = [](const clap_host * self)
    {
        Log.AtTrace().Write(STR_COMPONENT_BASENAME " CLAP Host received request to activate and start processing the plug-in.");
    };

    // Handles a request to schedule a call to plugin->on_main_thread(plugin) on the main thread.
    request_callback = [](const clap_host * self)
    {
        Log.AtTrace().Write(STR_COMPONENT_BASENAME " CLAP Host received request to schedule a call on the main thread.");

        auto This = (CLAP::Host *) self->host_data;

        if (This->_MainThreadCallbackPending.exchange(true))
            return;

        fb2k::inMainThread([This]()
        {
            This->_MainThreadCallbackPending = false;

            if (auto PlugIn = This->_EditorPlugIn)
                PlugIn->OnMainThread();
        });
    };

    _CurrentDSO = nullptr;
}

/// <summary>
/// Gets the CLAP plug-ins.
/// </summary>
std::vector<PlugInEntry> Host::GetPlugInEntries(const fs::path & directoryPath) noexcept
{
    _PlugInEntries.clear();

    if (directoryPath.empty())
        return _PlugInEntries;

    #define CLAP_SDK_VERSION TOSTRING(CLAP_VERSION_MAJOR) "." TOSTRING(CLAP_VERSION_MINOR) "." TOSTRING(CLAP_VERSION_REVISION)

    Log.AtInfo().Write(STR_COMPONENT_BASENAME " is built with CLAP " CLAP_SDK_VERSION ".");

    GetPlugInDescriptors_(directoryPath);

    std::sort(_PlugInEntries.begin(), _PlugInEntries.end(), [](const PlugInEntry & a, const PlugInEntry & b) { return a.Name < b.Name; });

    return _PlugInEntries;
}

/// <summary>
/// Loads a plug-in file and creates the plug-in with the specified index.
/// </summary>
bool Host::Load(const fs::path & filePath, uint32_t index)
{
    if (!core_api::is_main_thread())
        throw std::runtime_error("Host::Load() must be called from the main thread");

    if (filePath.empty() || (index == (uint32_t) -1))
        return false;

    critical_section_lock_t Lock(_CriticalSection);

    #pragma warning(disable: 4820)

    auto it = std::find_if(_PlugInModules.begin(), _PlugInModules.end(), [filePath, index](const DSO & m)
    {
        return ((m._FilePath == filePath) && (m._Index == index));
    });

    #pragma warning(default: 4820)

    if (it != _PlugInModules.end())
    {
        if (it->_Descriptor != nullptr) // Already loaded
        {
            _CurrentDSO = &*it;

            return true;
        }
    }
    else
    {
        _PlugInModules.push_back(DSO());

        it = _PlugInModules.end() - 1;
    }

    it->_FilePath = filePath;
    it->_Index    = index;

    it->_hModule = ::LoadLibraryW(msc::UTF8ToWide(filePath.string().c_str()).c_str());

    if (it->_hModule == NULL)
        return false;

    it->_Entry = (const clap_plugin_entry_t *) ::GetProcAddress(it->_hModule, "clap_entry");

    if ((it->_Entry == nullptr) || (it->_Entry->init == nullptr))
    {
        it->_Entry = nullptr;

        ::FreeLibrary(it->_hModule);
        it->_hModule = NULL;

        return false;
    }

    if (!it->_Entry->init(filePath.string().c_str()))
    {
        // init failed: do not call deinit.
        it->_Entry = nullptr;

        ::FreeLibrary(it->_hModule);
        it->_hModule = NULL;

        return false;
    }

    if (it->_Entry->get_factory == nullptr)
    {
        if (it->_Entry->deinit)
            it->_Entry->deinit();

        it->_Entry = nullptr;

        ::FreeLibrary(it->_hModule);
        it->_hModule = NULL;

        return false;
    }

    it->_Factory = (const clap_plugin_factory_t *) it->_Entry->get_factory(CLAP_PLUGIN_FACTORY_ID);

    if ((it->_Factory == nullptr) || (it->_Factory->get_plugin_descriptor == nullptr))
    {
        it->_Factory = nullptr;

        if (it->_Entry->deinit)
            it->_Entry->deinit();

        it->_Entry = nullptr;

        ::FreeLibrary(it->_hModule);
        it->_hModule = NULL;

        return false;
    }

    it->_Descriptor = it->_Factory->get_plugin_descriptor(it->_Factory, index);

    if (it->_Descriptor == nullptr)
    {
        it->_Factory = nullptr;

        if (it->_Entry->deinit)
            it->_Entry->deinit();

        it->_Entry = nullptr;

        ::FreeLibrary(it->_hModule);
        it->_hModule = NULL;

        return false;
    }

    _CurrentDSO = &*it;

    return true;
}

/// <summary>
/// Unloads the current DSO.
/// </summary>
void Host::Unload()
{
    if (!core_api::is_main_thread())
        throw std::runtime_error("Host::Unload() must be called from the main thread");

    critical_section_lock_t Lock(_CriticalSection);

    if (_CurrentDSO == nullptr)
        return;

    if (_CurrentDSO->_InstanceCount != 0)
        return;

    _CurrentDSO->_Descriptor = nullptr;
    _CurrentDSO->_Factory = nullptr;

    if (_CurrentDSO->_Entry != nullptr)
    {
        if (_CurrentDSO->_Entry->deinit)
            _CurrentDSO->_Entry->deinit();

        _CurrentDSO->_Entry = nullptr;
    }

    if (_CurrentDSO->_hModule != NULL)
    {
        ::FreeLibrary(_CurrentDSO->_hModule);
        _CurrentDSO->_hModule = NULL;
    }
}

/// <summary>
/// Creates a new instance of the plug-in.
/// </summary>
std::shared_ptr<PlugIn> Host::CreatePlugIn()
{
    if (!core_api::is_main_thread())
        throw std::runtime_error("Host::CreatePlugIn() must be called from the main thread");

    critical_section_lock_t Lock(_CriticalSection);

    if (_CurrentDSO == nullptr)
        return nullptr;

    auto * Instance = _CurrentDSO->_Factory->create_plugin(_CurrentDSO->_Factory, this, _CurrentDSO->_Descriptor->id);

    if (Instance == nullptr)
        return nullptr;

    ++_CurrentDSO->_InstanceCount;

    auto p = std::make_shared<PlugIn>(GetPlugInId(), this, Instance);

    return p;
}

/// <summary>
/// Destroys a plug-in instance.
/// </summary>
void Host::DestroyPlugIn()
{
    if (!core_api::is_main_thread())
        throw std::runtime_error("Host::DestroyPlugIn() must be called from the main thread");

    critical_section_lock_t Lock(_CriticalSection);

    if (_CurrentDSO == nullptr)
        return;

    if (_CurrentDSO->_InstanceCount == 0)
        return;

    --_CurrentDSO->_InstanceCount;
}

/// <summary>
/// Opens the editor of the plug-in.
/// </summary>
void Host::OpenEditor(PlugIn * plugIn, HWND hWnd, bool isFloating)
{
    if (!core_api::is_main_thread())
        throw std::runtime_error("Host::OpenEditor() must be called from the main thread");

    if (!::IsWindow(hWnd))
        return;

    if (!plugIn->CreateGUI(isFloating))
        return;

    plugIn->LoadState(CfgCLAPConfig[GetPlugInId()]);

    Window::Context p =
    {
        ._Host = this,
        ._PlugIn = plugIn,
    };

    _EditorPlugIn = plugIn;

    Window w;

    w.DoModal(hWnd, (LPARAM) &p);

    UnregisterTimers();

    _EditorWindow = NULL;
    _EditorPlugIn = nullptr;
    _MainThreadCallbackPending = false;
    _ParamsFlushPending = false;

    CfgCLAPConfig[GetPlugInId()] = plugIn->SaveState();

    plugIn->DestroyGUI();
}

#pragma region Private

/// <summary>
/// Registers a periodic timer for the plug-in.
/// </summary>
bool Host::RegisterTimer(uint32_t period, clap_id * timerId) noexcept
{
    if (!core_api::is_main_thread() || (_EditorWindow == NULL) || (timerId == nullptr))
        return false;

    const clap_id Id = _NextTimerId++;
    const UINT_PTR Handle = ::SetTimer(_EditorWindow, (UINT_PTR) Id, period, nullptr);

    if (Handle == 0)
        return false;

    _Timers.push_back({ Id, Handle });
    *timerId = Id;

    return true;
}

/// <summary>
/// Unregisters a periodic timer for the plug-in.
/// </summary>
bool Host::UnregisterTimer(clap_id timerId) noexcept
{
    if (!core_api::is_main_thread())
        return false;

    auto it = std::find_if(_Timers.begin(), _Timers.end(), [timerId](const Timer & timer)
    {
        return timer.Id == timerId;
    });

    if (it == _Timers.end())
        return false;

    if (_EditorWindow != NULL)
        ::KillTimer(_EditorWindow, it->Handle);

    _Timers.erase(it);

    return true;
}

/// <summary>
/// Unregisters all periodic timers for the plug-in.
/// </summary>
void Host::UnregisterTimers() noexcept
{
    if (_EditorWindow != NULL)
    {
        for (const auto & Timer : _Timers)
            ::KillTimer(_EditorWindow, Timer.Handle);
    }

    _Timers.clear();
}

/// <summary>
/// Handles a periodic timer registered by the plug-in.
/// </summary>
void Host::OnTimer(UINT_PTR timerId) noexcept
{
    auto it = std::find_if(_Timers.begin(), _Timers.end(), [timerId](const Timer & timer)
    {
        return timer.Handle == timerId;
    });

    if (it == _Timers.end())
        return;

    if (auto PlugIn = _EditorPlugIn)
        PlugIn->OnTimer(it->Id);
}

/// <summary>
/// Rescans the parameters of the plug-in.
/// </summary>
void Host::RescanParameterss(clap_param_rescan_flags flags) noexcept
{
    const uint32_t SupportedFlags = CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_TEXT | CLAP_PARAM_RESCAN_INFO | CLAP_PARAM_RESCAN_ALL;

    if ((flags & ~SupportedFlags) != 0)
        Log.AtWarn().Write(STR_COMPONENT_BASENAME " CLAP plug-in requested a parameter rescan with unsupported flags 0x%08X.", flags & ~SupportedFlags);

    if ((flags & CLAP_PARAM_RESCAN_ALL) != 0)
    {
        Log.AtTrace().Write(STR_COMPONENT_BASENAME " CLAP plug-in requested a rescan of all parameters.");

        _ParamsFlushPending = false;

        return;
    }

    if ((flags & CLAP_PARAM_RESCAN_INFO) != 0)
        Log.AtTrace().Write(STR_COMPONENT_BASENAME " CLAP plug-in requested a rescan of parameter information.");

    if ((flags & CLAP_PARAM_RESCAN_TEXT) != 0)
        Log.AtTrace().Write(STR_COMPONENT_BASENAME " CLAP plug-in requested a rescan of parameter text.");

    if ((flags & CLAP_PARAM_RESCAN_VALUES) != 0)
    {
        Log.AtTrace().Write(STR_COMPONENT_BASENAME " CLAP plug-in requested a rescan of parameter values.");
        _ParamsFlushPending = false;
    }
}

/// <summary>
/// Clears references to a parameter.
/// </summary>
void Host::ClearParameters(clap_id paramId, clap_param_clear_flags flags) noexcept
{
    const uint32_t SupportedFlags = CLAP_PARAM_CLEAR_ALL | CLAP_PARAM_CLEAR_AUTOMATIONS | CLAP_PARAM_CLEAR_MODULATIONS;

    if ((flags & ~SupportedFlags) != 0)
        Log.AtWarn().Write(STR_COMPONENT_BASENAME " CLAP plug-in requested parameter %u to be cleared with unsupported flags 0x%08X.", paramId, flags & ~SupportedFlags);

    if ((flags & CLAP_PARAM_CLEAR_ALL) != 0)
    {
        Log.AtTrace().Write(STR_COMPONENT_BASENAME " CLAP plug-in requested all references to parameter %u to be cleared.", paramId);

        return;
    }

    if ((flags & CLAP_PARAM_CLEAR_AUTOMATIONS) != 0)
        Log.AtTrace().Write(STR_COMPONENT_BASENAME " CLAP plug-in requested automation references to parameter %u to be cleared.", paramId);

    if ((flags & CLAP_PARAM_CLEAR_MODULATIONS) != 0)
        Log.AtTrace().Write(STR_COMPONENT_BASENAME " CLAP plug-in requested modulation references to parameter %u to be cleared.", paramId);
}

/// <summary>
/// Gets the CLAP plug-ins.
/// </summary>
void Host::GetPlugInDescriptors_(const fs::path & directoryPath) noexcept
{
    try
    {
        for (const auto & Entry : fs::directory_iterator(directoryPath))
        {
            if (Entry.is_directory())
            {
                GetPlugInDescriptors_(Entry.path());
            }
            else
            if (msc::IsOneOf(Entry.path().extension().string().c_str(), { ".clap", ".dll" }))
            {
                Log.AtInfo().Write(STR_COMPONENT_BASENAME " is examining \"%s\"...", (const char *) Entry.path().u8string().c_str());

                #pragma warning(disable: 4820) // 'x' bytes padding
                GetPlugInEntries(Entry.path(), [this, Entry](const std::string & id, const std::string & plugInName, uint32_t index, bool hasGUI)
                {
                    PlugInEntry PlugIn =
                    {
                        .Id        = id,
                        .Name      = plugInName,
                        .Index     = index,
                        .FilePath  = Entry.path(),
                        .HasEditor = hasGUI
                    };

                    _PlugInEntries.push_back(PlugIn);
                });
                #pragma warning(default: 4820)
            }
        }
    }
    catch (const std::exception & e)
    {
        Log.AtError().Write(STR_COMPONENT_BASENAME " failed to get CLAP plug-ins: %s", e.what());
    }
}

/// <summary>
/// Gets the CLAP plug-ins in plug-in file.
/// </summary>
void Host::GetPlugInEntries(const fs::path & filePath, const std::function<void(const std::string & id, const std::string & name, uint32_t index, bool hasGUI)> & callback) noexcept
{
    HMODULE hModule = ::LoadLibraryW(msc::UTF8ToWide((const char *) filePath.u8string().c_str()).c_str());

    if (hModule == NULL)
        return;

    auto PlugInEntry = (const clap_plugin_entry_t *) ::GetProcAddress(hModule, "clap_entry");

    try
    {
        if ((PlugInEntry != nullptr) && (PlugInEntry->init != nullptr) && PlugInEntry->init((const char *) filePath.u8string().c_str()))
        {
            const auto * Factory = (const clap_plugin_factory_t *) PlugInEntry->get_factory(CLAP_PLUGIN_FACTORY_ID);

            if (Factory != nullptr)
            {
                uint32_t PlugInCount = Factory->get_plugin_count(Factory);

                for (uint32_t i = 0; i < PlugInCount; ++i)
                {
                    const auto * Descriptor = Factory->get_plugin_descriptor(Factory, i);

                    if (Descriptor != nullptr)
                    {
                        #define SafeString(x) ((x) != nullptr ? (x) : "")

                        Log.AtInfo().Write
                        (
                            "Id: \"%s\", Name: \"%s\", Version: \"%s\", Description: \"%s\", Vendor: \"%s\", URL: \"%s\", Manual URL: \"%s\", Support URL: \"%s\", CLAP Version: %d.%d.%d",
                            SafeString(Descriptor->id), SafeString(Descriptor->name), SafeString(Descriptor->version), SafeString(Descriptor->description),
                            SafeString(Descriptor->vendor), SafeString(Descriptor->url), SafeString(Descriptor->manual_url), SafeString(Descriptor->support_url),
                            Descriptor->clap_version.major, Descriptor->clap_version.minor, Descriptor->clap_version.revision
                        );

                        if (::clap_version_is_compatible(Descriptor->clap_version))
                        {
                            auto * PlugIn = Factory->create_plugin(Factory, this, Descriptor->id);

                            if (PlugIn != nullptr)
                            {
                                if (PlugIn->init(PlugIn))
                                {
                                    if (VerifyNotePorts(PlugIn, SafeString(Descriptor->name)) && VerifyAudioPorts(PlugIn, SafeString(Descriptor->name)))
                                        callback(std::string(Descriptor->id), std::string(Descriptor->name), i, HasGUI(PlugIn, false));
                                }
                                else
                                    Log.AtError().Write(STR_COMPONENT_BASENAME " failed to initialize CLAP plug-in \"%s\".", SafeString(Descriptor->name));

                                PlugIn->destroy(PlugIn);
                            }
                        }
                        else
                            Log.AtInfo().Write
                            (
                                STR_COMPONENT_BASENAME " CLAP host CLAP version %d.%d.%d is not compatible with plug-in \"%s\" CLAP version %d.%d.%d.",
                                CLAP_VERSION.major, CLAP_VERSION.minor, CLAP_VERSION.revision,
                                SafeString(Descriptor->name), Descriptor->clap_version.major, Descriptor->clap_version.minor, Descriptor->clap_version.revision
                            );
                    }
                }
            }

            PlugInEntry->deinit();
        }
    }
    catch (const std::exception & e)
    {
        Log.AtError().Write(STR_COMPONENT_BASENAME " failed while examining CLAP plug-in: %s", e.what());
    }
    catch (...)
    {
        Log.AtError().Write(STR_COMPONENT_BASENAME " failed while examining CLAP plug-in: unknown exception.");
    }

    ::FreeLibrary(hModule);
}

/// <summary>
/// Verifies if the note ports of the plug-in meet our conditions.
/// </summary>
bool Host::VerifyNotePorts(const clap_plugin_t * plugIn, const char * plugInName) noexcept
{
    if (plugIn->get_extension == nullptr)
        return true;

    const auto NotePorts = (const clap_plugin_note_ports_t *) plugIn->get_extension(plugIn, CLAP_EXT_NOTE_PORTS);

    if (NotePorts == nullptr)
    {
        Log.AtError().Write(STR_COMPONENT_BASENAME " does not support CLAP plug-in \"%s\" without the Note Ports extension.", plugInName);

        return false;
    }

    const bool InputPort = true;

    const auto InputPortCount = NotePorts->count(plugIn, InputPort);

    if (InputPortCount < 1)
    {
        Log.AtError().Write(STR_COMPONENT_BASENAME " does not support CLAP plug-in \"%s\" without a MIDI input port.", plugInName);

        return false;
    }

    clap_note_port_info PortInfo = {};

    const uint32_t PortIndex = 0;

    if (!NotePorts->get(plugIn, PortIndex, InputPort, &PortInfo))
    {
        Log.AtError().Write(STR_COMPONENT_BASENAME " failed to get input port information from CLAP plug-in \"%s\".", plugInName);

        return false;
    }

    if ((PortInfo.supported_dialects & CLAP_NOTE_DIALECT_MIDI) == 0)
    {
        Log.AtError().Write(STR_COMPONENT_BASENAME " does not support CLAP \"%s\" with note ports without MIDI dialect support.", plugInName);

        return false;
    }

    return true;
}

/// <summary>
/// Verifies the audio ports of the plug-in meet our conditions.
/// </summary>
bool Host::VerifyAudioPorts(const clap_plugin_t * plugIn, const char * plugInName) noexcept
{
    if (plugIn->get_extension == nullptr)
        return true;

    const auto AudioPorts = (const clap_plugin_audio_ports_t *) plugIn->get_extension(plugIn, CLAP_EXT_AUDIO_PORTS);

    if (AudioPorts == nullptr)
    {
        Log.AtError().Write(STR_COMPONENT_BASENAME " does not support CLAP plug-in \"%s\" without the Audio Ports extension.", plugInName);

        return false;
    }

    const bool OutputPort = false;

    const auto OutputPortCount = AudioPorts->count(plugIn, OutputPort);

    if (OutputPortCount < 1)
    {
        Log.AtError().Write(STR_COMPONENT_BASENAME " does not support CLAP plug-in \"%s\" without an audio output port.", plugInName);

        return false;
    }

    const uint32_t PortIndex = 0;

    clap_audio_port_info OutPortInfo = { };

    if (!AudioPorts->get(plugIn, PortIndex, OutputPort, &OutPortInfo))
    {
        Log.AtError().Write(STR_COMPONENT_BASENAME " failed to get output port information from CLAP plug-in \"%s\".", plugInName);

        return false;
    }

    if (!(OutPortInfo.channel_count == 2 && ::strcmp(OutPortInfo.port_type, CLAP_PORT_STEREO) == 0))
    {
        Log.AtError().Write(STR_COMPONENT_BASENAME " does not support CLAP plug-in \"%s\" with more than 2 output channels in stereo.", plugInName);

        return false;
    }

    return true;
}

/// <summary>
/// Returns true if the specified plug-in has a GUI.
/// </summary>
bool Host::HasGUI(const clap_plugin_t * plugIn, bool isFloatingGUI) noexcept
{
    // Must be called after clap_plugin_t::init().
    if (plugIn->get_extension == nullptr)
        return false;

    const auto * GUI = (const clap_plugin_gui_t *) plugIn->get_extension(plugIn, CLAP_EXT_GUI);

    if (GUI == nullptr)
        return false;

    if (!GUI->is_api_supported(plugIn, CLAP_WINDOW_API_WIN32, isFloatingGUI))
        return false;

    return true;
}

/// <summary>
/// Implements the host's CLAP_EXT_AUDIO_PORTS extension.
/// </summary>
const clap_host_audio_ports_t Host::GetAudioPortsExtension =
{
   // Checks if the host allows a plugin to change a given aspect of the audio ports definition.
   .is_rescan_flag_supported = [](const clap_host_t * self, uint32_t flag) -> bool
    {
        return false; // TODO
    },

   // Rescan the full list of audio ports according to the flags. It is illegal to ask the host to rescan with a flag that is not supported. Certain flags require the plugin to be de-activated.
   .rescan = [](const clap_host_t * self, uint32_t flags)
    {
        // TODO
    },
};

/// <summary>
/// Implements the host's CLAP_EXT_AUDIO_PORTS_CONFIG extension.
/// Plugins with very complex configuration possibilities should let the user configure the ports from the plugin GUI, and call clap_host_audio_ports.rescan(CLAP_AUDIO_PORTS_RESCAN_ALL).
/// </summary>
const clap_host_audio_ports_config_t Host::GetAudioPortsConfigExtension =
{
    // Rescan the full list of configs.
    .rescan = [](const clap_host_t * self)
    {
        // TODO
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_CONTEXT_MENU extension.
/// This extension lets the host and plugin exchange menu items and let the plugin ask the host to show its context menu.
/// </summary>
const clap_host_context_menu_t Host::GetContextMenuExtension =
{
    // Insert host's menu items into the menu builder. If target is null, assume global context. Returns true on success.
    .populate = [](const clap_host_t * self, const clap_context_menu_target_t * target, const clap_context_menu_builder_t * builder) -> bool
    {
        return false; // TODO
    },

    // Performs the given action, which was previously provided to the plugin via populate(). If target is null, assume global context. Returns true on success.
    .perform = [](const clap_host_t * self, const clap_context_menu_target_t * target, clap_id action_id) -> bool
    {
        return false; // TODO
    },

    // Returns true if the host can display a popup menu for the plugin. This may depend upon the current windowing system used to display the plugin, so the return value is invalidated after creating the plugin window.
    .can_popup = [](const clap_host_t * self) -> bool
    {
        return false; // TODO
    },

    // Shows the host popup menu for a given parameter.
    // If the plugin is using embedded GUI, then x and y are relative to the plugin's window, otherwise they're absolute coordinate, and screen index might be set accordingly.
    // If target is null, assume global context. Returns true on success.
    .popup = [](const clap_host_t * host, const clap_context_menu_target_t * target, int32_t screen_index, int32_t x, int32_t y) -> bool
    {
        return false; // TODO
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_GUI extension.
/// </summary>
const clap_host_gui_t Host::GetGUIExtension =
{
    // The host should call get_resize_hints() again.
    .resize_hints_changed = [](const clap_host_t * self)
    {
        // TODO
    },

    // Request the host to resize the client area to width, height. Return true if the new size is accepted, false otherwise. The host doesn't have to call set_size().
    //
    // Note: if not called from the main thread, then a return value simply means that the host acknowledged the request and will process it asynchronously.
    // If the request then can't be satisfied then the host will call set_size() to revert the operation.
    .request_resize = [](const clap_host_t * self, uint32_t width, uint32_t height) -> bool
    {
        if (!core_api::is_main_thread())
            return false;

        auto This = (CLAP::Host *) self->host_data;

        if (This->_EditorWindow == NULL)
            return false;

        // Client-area resize; adjust for non-client metrics if your Window helper requires it.
        return ::SetWindowPos(This->_EditorWindow, NULL, 0, 0, (int) width, (int) height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
    },

    // Request the host to show the plugin gui. Return true on success, false otherwise.
    .request_show = [](const clap_host_t * self) -> bool
    {
        if (!core_api::is_main_thread())
            return false;

        auto This = (CLAP::Host *) self->host_data;

        if (This->_EditorWindow == NULL)
            return false;

        return ::ShowWindow(This->_EditorWindow, SW_SHOW) != FALSE;
    },

    // Request the host to hide the plugin gui. Return true on success, false otherwise.
    .request_hide = [](const clap_host_t * self) -> bool
    {
        if (!core_api::is_main_thread())
            return false;

        auto This = (CLAP::Host *) self->host_data;

        if (This->_EditorWindow == NULL)
            return false;

        return ::ShowWindow(This->_EditorWindow, SW_HIDE) != FALSE;
    },

    // The floating window has been closed, or the connection to the gui has been lost.
    // If was_destroyed() is true, then the host must call clap_plugin_gui->destroy() to acknowledge the gui destruction.
    .closed = [](const clap_host_t * self, bool was_destroyed)
    {
        // TODO
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_LATENCY extension.
/// </summary>
const clap_host_latency_t Host::GetLatencyExtension =
{
    // Tell the host that the latency changed.
    // The latency is only allowed to change during plugin->activate. If the plugin is activated, call host->request_restart()
    .changed = [](const clap_host_t * self)
    {
        Log.AtInfo().Write(STR_COMPONENT_BASENAME " CLAP player has changed the latency.");
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_LOG extension.
/// </summary>
const clap_host_log_t Host::GetLogExtension
{
    // Logs a message from the plug-in.
    .log =  [](const clap_host_t * self, clap_log_severity severity, const char * message)
    {
        switch (severity)
        {
            case CLAP_LOG_DEBUG:    { Log.AtDebug().Write(STR_COMPONENT_BASENAME " CLAP plug-in Debug: %s",   message); break; }
            case CLAP_LOG_INFO:     { Log.AtInfo() .Write(STR_COMPONENT_BASENAME " CLAP plug-in Info: %s",    message); break; }
            case CLAP_LOG_WARNING:  { Log.AtWarn() .Write(STR_COMPONENT_BASENAME " CLAP plug-in Warning: %s", message); break; }
            case CLAP_LOG_ERROR:    { Log.AtError().Write(STR_COMPONENT_BASENAME " CLAP plug-in Error: %s",   message); break; }
            case CLAP_LOG_FATAL:    { Log.AtFatal().Write(STR_COMPONENT_BASENAME " CLAP plug-in Fatal: %s",   message); break; }

            case CLAP_LOG_PLUGIN_MISBEHAVING:
            {
                Log.AtWarn().Write(STR_COMPONENT_BASENAME " noticed CLAP plug-in is misbehaving: %s", message); break;
            }
        }
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_NOTE_NAME extension.
/// </summary>
const clap_host_note_name_t Host::GetNoteNameExtension
{
    // Informs the host that the note names have changed.
    .changed = [](const clap_host_t * self)
    {
        Log.AtInfo().Write(STR_COMPONENT_BASENAME " CLAP player has changed the note names.");
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_NOTE_PORTS extension.
/// </summary>
const clap_host_note_ports_t Host::GetNotePortsExtension =
{
    // Queries which dialects the host supports.
    .supported_dialects = [](const clap_host_t * self) -> uint32_t
    {
        return CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI | CLAP_NOTE_DIALECT_MIDI_MPE | CLAP_NOTE_DIALECT_MIDI2;
    },

    // Rescans the full list of note ports according to the flags.
    .rescan = [](const clap_host_t * self, uint32_t flags)
    {
        // TODO
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_PARAMS extension.
/// </summary>
const clap_host_params_t Host::GetParamsExtension
{
    // Rescan the full list of parameters according to the flags.
    .rescan = [](const clap_host_t * self, clap_param_rescan_flags flags)
    {
        auto This = (CLAP::Host *) self->host_data;

        if (core_api::is_main_thread())
        {
            This->RescanParameterss(flags);

            return;
        }

        #pragma warning(disable: 4820)

        fb2k::inMainThread([This, flags]()
        {
            This->RescanParameterss(flags);
        });
    },

    // Clears references to a parameter.
    .clear = [](const clap_host_t * self, clap_id param_id, clap_param_clear_flags flags)
    {
        auto This = (CLAP::Host *) self->host_data;

        if (core_api::is_main_thread())
        {
            This->ClearParameters(param_id, flags);

            return;
        }

        fb2k::inMainThread([This, param_id, flags]()
        {
            This->ClearParameters(param_id, flags);
        });
    },

    // Request a parameter flush.
    .request_flush = [](const clap_host_t * self)
    {
        auto This = (CLAP::Host *) self->host_data;

        if (This->_ParamsFlushPending.exchange(true))
            return;

        fb2k::inMainThread([This]()
        {
            This->_ParamsFlushPending = false;

            if (auto PlugIn = This->_EditorPlugIn)
            {
                if (!PlugIn->IsProcessing())
                {
                    InputEvents InputEvents;
                    OutputEvents OutputEvents;

                    PlugIn->FlushParams(&InputEvents, &OutputEvents);
                }
            }
        });
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_POSIX_FD_SUPPORT extension.
/// </summary>
const clap_host_posix_fd_support_t Host::GetPOSIXFDSupportExtension
{
    // Returns true on success.
    .register_fd = [](const clap_host_t * self, int fd, clap_posix_fd_flags_t flags) -> bool
    {
        return false; // TODO
    },

    // Returns true on success.
    .modify_fd = [](const clap_host_t * self, int fd, clap_posix_fd_flags_t flags) -> bool
    {
        return false; // TODO
    },

    // Returns true on success.
    .unregister_fd = [](const clap_host_t * self, int fd) -> bool
    {
        return false; // TODO
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_STATE extension. The plug-in reports its state has changed and should be saved again. If a parameter value changes, then it is implicit that the state is dirty.
/// </summary>
const clap_host_state_t Host::GetStateExtension
{
    .mark_dirty = [](const clap_host_t * self)
    {
        // TODO
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_THREAD_CHECK extension. This interface is useful to do runtime checks and make sure that the functions are called on the correct threads. It is highly recommended that hosts implement this extension.
/// </summary>
const clap_host_thread_check_t Host::GetThreadCheckExtension
{
    // Returns true if "this" thread is the main thread.
    .is_main_thread = [](const clap_host_t * self) -> bool
    {
        return core_api::is_main_thread();
    },

    // Returns true if "this" thread is one of the audio threads.
    // NOTE: Any non-main thread currently counts as audio. Prefer storing the
    // real audio thread id at the start of process() on the Host (header member).
    .is_audio_thread = [](const clap_host_t * self) -> bool
    {
        return !core_api::is_main_thread();
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_POOL_CHECK extension.
/// </summary>
const clap_host_thread_pool_t Host::GetThreadPoolExtension
{
    // Schedule num_tasks jobs in the host thread pool.
    .request_exec = [](const clap_host_t * self, uint32_t taskCount) -> bool
    {
        return false; // TODO
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_TIMER_SUPPORT extension.
/// </summary>
const clap_host_timer_support_t Host::GetTimerSupportExtension
{
    // Registers a periodic timer. The host may adjust the period if it is under a certain threshold. 30 Hz should be allowed. Returns true on success.
    .register_timer = [](const clap_host_t * self, uint32_t period_ms, clap_id * timerId) -> bool
    {
        auto This = (CLAP::Host *) self->host_data;

        return This->RegisterTimer(period_ms, timerId);
    },

    // Returns true on success.
    .unregister_timer = [](const clap_host_t * self, clap_id timerId) -> bool
    {
        auto This = (CLAP::Host *) self->host_data;

        return This->UnregisterTimer(timerId);
    }
};

/// <summary>
/// Implements the host's CLAP_EXT_VOICE_INFO extension.
/// </summary>
const clap_host_voice_info_t Host::GetVoiceInfoExtension
{
    // Informs the host that the voice info has changed
    .changed = [](const clap_host_t * self)
    {
        Log.AtDebug().Write(STR_COMPONENT_BASENAME " CLAP player has changed its voice configuration");
    }
};

#pragma endregion
}

CLAP::Host _CLAPHost;
