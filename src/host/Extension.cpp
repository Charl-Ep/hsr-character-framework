#include <hksr/framework/host/FrameworkHost.hpp>
#include <hksr/framework/serialization/PresentationProfileFiles.hpp>
#include <hksr/runtime/RuntimeAvailability.hpp>
#include <hksr/animation/CatalogRevision.hpp>
#include <hksr/framework/http/HttpControl.hpp>
#include "../ui/Overlay.hpp"
#include "../ui/PresentHook.hpp"
#include "DiagnosticQueue.hpp"
#include "StopDrain.hpp"
#if HKSR_DEVELOPMENT
#include "../development/ObservationBridge.hpp"
#include "../../tools/DevelopmentControl.hpp"
#include "../../tools/VisualProgramInputs.hpp"
#endif
#include <Windows.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <share.h>
#include <cstring>
#include <sstream>
#include <iomanip>

namespace {
struct Extension {
    hksr::framework::detail::DiagnosticQueue diagnostics;
    std::uint64_t reported_log_loss = 0;
    FILE* log = nullptr;
    HANDLE wake = nullptr;
    std::atomic<bool> stop{false}, done{false};
    std::shared_ptr<hksr::framework::FrameworkHost> framework;
    hksr::api::RuntimeSubscription runtime;
    hksr::api::RuntimeDiagnosticSubscription startup_diagnostics;
    std::unique_ptr<hksr::framework::HttpControl> http;
    std::shared_ptr<hksr::framework::LayoutIo> layouts;
    std::shared_ptr<hksr::framework::ActionSourceStore> action_sources;
    std::filesystem::path root_dir;
    std::filesystem::path http_settings;
    std::optional<std::filesystem::file_time_type> http_modified;
    bool http_checked = false;
    std::string http_error;
    void ReadHttpSettings() {
        if (!framework)
            return;
        std::error_code error;
        const auto time = std::filesystem::last_write_time(http_settings, error);
        const auto modified = error ? std::optional<std::filesystem::file_time_type>{} : time;
        if (!http_checked || http_modified != modified) {
            http_checked = true;
            http_modified = modified;
            // Revoking/changing access stops old connections first. Invalid
            // configuration leaves HTTP disabled, never stale credentials live.
            if (http)
                http->Stop();
            try {
                const auto settings = hksr::framework::ReadHttpSettings(http_settings);
                if (!http)
                    http = std::make_unique<hksr::framework::HttpControl>(framework->Application());
                http->Start(settings);
                http_error.clear();
                if (settings.enabled)
                    Log("HTTP listening address=" + settings.address + " port=" + std::to_string(settings.port));
                else
                    Log("HTTP disabled");
            } catch (const std::exception& e) {
                http_error = e.what();
                Log("HTTP: " + http_error);
            }
        }
        if (http) {
            const auto status = http->Status();
            if (!status.error.empty() && status.error != http_error) {
                http_error = status.error;
                Log("HTTP: " + http_error);
            }
        }
    }
#if HKSR_DEVELOPMENT
    std::unique_ptr<hksr::research::DevelopmentControl> control;
    std::shared_ptr<hksr::research::VisualProgramOverrides> visual_inputs =
        std::make_shared<hksr::research::VisualProgramOverrides>();
    std::filesystem::path control_requests;
    std::filesystem::file_time_type control_modified{};
    void ReadControlRequests() {
        if (!framework)
            return;
        std::error_code timing_error;
        framework->SetOperationTracing(
            std::filesystem::exists(root_dir / L"ENABLE_OPERATION_TIMING", timing_error) && !timing_error);
        if (!control)
            control = std::make_unique<hksr::research::DevelopmentControl>(
                GetCurrentProcessId(),
                hksr::research::DevelopmentControl::Services{
                    [this](auto command, auto reply) {
                        return framework->Application().Post(std::move(command), std::move(reply));
                    },
                    [this] { return framework->Application().Snapshot(); },
                    [this](auto character, auto inputs) { visual_inputs->Set(character, std::move(inputs)); },
                    [this](auto character, auto signal) { visual_inputs->Push(character, std::move(signal)); },
                    [this] { return hksr::research::ReadTaskCatalogInputs(root_dir / L"Scripts"); },
                    [this](const auto& descriptor) {
                        return hksr::research::ReadExternalPackage(descriptor,
                                                                   [this](const auto& message) { Log(message); });
                    },
                    [this] {
                        return hksr::framework::ReadNpcActionPackages(root_dir / L"ActionPackages",
                                                                      root_dir / L"NpcActionPackages");
                    }});
        std::error_code error;
        const auto modified = std::filesystem::last_write_time(control_requests, error);
        if (!error && modified != control_modified) {
            std::ifstream input(control_requests, std::ios::binary);
            if (input) {
                control->Submit(std::string((std::istreambuf_iterator<char>(input)), {}));
                control_modified = modified;
            }
        }
        for (const auto& reply : control->Drain())
            Log("development-control " + reply);
    }
#endif
    hksr::framework::ui::Overlay menu;
    void Log(const std::string& text) {
        diagnostics.Push(GetTickCount64(), GetCurrentThreadId(), text);
    }
    void LogStartup(const hksr::api::RuntimeDiagnostic& event) {
        using hksr::api::RuntimeDiagnosticPhase;
        std::ostringstream line;
        const char* phase = event.phase == RuntimeDiagnosticPhase::Begin ? "begin" :
                            event.phase == RuntimeDiagnosticPhase::Failed ? "failed" : "end";
        line << "sdk-startup phase=" << phase << " scope=" << event.scope << " parent=" << event.parent
             << " operation=" << event.operation << " elapsed_us=" << event.elapsed_us
             << " detail=" << std::quoted(event.detail);
        Log(line.str());
    }
    void FlushLog() {
        diagnostics.Pump([this](const auto& batch) {
            for (const auto& record : batch) {
                if (log) {
                    if (fprintf(log, "[%llu thread=%lu] %s\n", record.time, record.thread, record.text.c_str()) < 0)
                        throw std::runtime_error("diagnostic write failed");
                } else
                    OutputDebugStringA(record.text.c_str());
            }
            if (log && fflush(log) != 0)
                throw std::runtime_error("diagnostic flush failed");
        });
        const auto lost = diagnostics.Lost();
        if (lost != reported_log_loss) {
            reported_log_loss = lost;
            const auto text = "Framework diagnostic delivery uncertain/lost records=" + std::to_string(lost) + "\n";
            OutputDebugStringA(text.c_str()); // worker only; never silently claim delivery
            if (log) {
                fprintf(log, "%s", text.c_str());
                fflush(log);
            }
        }
    }
};
// Pinned lifetime: no worker joins, UI destruction or hook removal in detach.
Extension& State() {
    static auto* value = new Extension;
    return *value;
}
void Run() {
    auto& s = State();
    using namespace hksr::api;
    bool started = false, menu_attempted = false;
    std::string last_frame_error, preferences_error;
    auto availability = RuntimeAvailability::WaitingModules;
    bool reported = false;
    auto phase = RuntimeHostPhase::Starting;
    while (!s.stop) {
        const auto preference = s.menu.FlushPreferences();
        if (preference != preferences_error) {
            preferences_error = preference;
            if (!preference.empty())
                s.Log(preference);
        }
#if HKSR_DEVELOPMENT
        s.ReadControlRequests();
#endif
        if (!started) {
            const auto observed = ObserveRuntimeAvailability();
            if (!reported || availability != observed.state) {
                reported = true;
                availability = observed.state;
                s.Log("bootstrap observation=" + std::to_string(static_cast<int>(observed.state)) + " " +
                      observed.error);
            }
            if (observed.state == RuntimeAvailability::Unsupported)
                return;
            if (observed.state == RuntimeAvailability::Available) {
                s.Log("official initialization critical section completed; starting SDK worker");
                s.framework =
                    std::make_shared<hksr::framework::FrameworkHost>([&s](const std::string& text) { s.Log(text); });
                s.framework->SetLayoutIo(s.layouts);
                {
                    std::error_code tpl_error;
                    const auto tpl = s.root_dir / L"Assets" / L"exploration-base-controller.bundle";
                    if (std::filesystem::is_regular_file(tpl, tpl_error) && !tpl_error) {
                        s.framework->SetExplorationControllerTemplate(tpl.u8string());
                        s.Log("exploration controller template=" + tpl.u8string());
                    } else {
                        s.Log("exploration controller template missing: " + tpl.u8string());
                    }
                }
                try {
                    auto library = hksr::framework::ReadNpcActionPackages(s.root_dir / L"ActionPackages",
                                                                          s.root_dir / L"NpcActionPackages");
                    for (const auto& notice : library->notices)
                        s.Log("NPC action package: " + notice);
                    for (const auto& error : library->file_errors)
                        s.Log("NPC action package: " + error);
                    s.framework->SetNpcActionPackages(std::move(library));
                } catch (const std::exception& error) {
                    s.Log("NPC action package directory: " + std::string(error.what()));
                }
                try {
                    auto audio = hksr::framework::ReadActorAudioCatalog(s.root_dir / L"AudioCatalog" / L"events.json");
                    for (const auto& issue : audio.issues)
                        s.Log("actor audio catalog " + issue.location + " " + issue.event + ": " + issue.error);
                    for (const auto& issue : audio.native_cue_issues)
                        s.Log("native voice coverage " + issue.source_config + ": " + issue.error);
                    s.framework->SetActorAudioEvents(std::move(audio.events));
                    s.framework->SetNativeVoiceCues(std::move(audio.native_cues), std::move(audio.native_cue_issues));
                } catch (const std::exception& error) {
                    s.Log("actor audio catalog unavailable: " + std::string(error.what()));
                }
                try {
                    auto revision = ReadInstalledCatalogRevision();
                    s.action_sources = std::make_shared<hksr::framework::ActionSourceStore>(
                        s.root_dir / L"ActionCatalog" / L"sources.json",
                        s.root_dir / L"Cache" / L"ActionCatalog" / L"sources.json",
                        [&s](const auto& message) { s.Log(message); });
                    s.action_sources->Load();
                    s.framework->SetActionSources(s.action_sources, std::move(revision));
                } catch (const std::exception& e) {
                    s.Log("action sources unavailable: " + std::string(e.what()));
                }
                auto profiles = std::make_shared<hksr::framework::PresentationProfiles>(
                    hksr::framework::ReadPresentationProfiles(s.root_dir / L"PresentationProfiles"));
                for (const auto& error : profiles->errors)
                    s.Log("presentation profile: " + error);
                s.Log("presentation profiles loaded=" + std::to_string(profiles->sources.size()));
                s.framework->SetPresentationProfiles(std::move(profiles));
                std::shared_ptr<RuntimeClient> client = s.framework;
#if HKSR_DEVELOPMENT
                s.framework->EnableTaskDevelopment();
                s.framework->SetVisualProgramProviders(hksr::research::CreateVisualProgramProviders(s.visual_inputs));
#endif
                try {
                    auto programs = hksr::framework::ReadScriptLibrary(s.root_dir / L"Scripts");
                    s.Log("script sources loaded=" + std::to_string(programs.sources.size()) +
                          " scripts=" + std::to_string(programs.catalogs.size()));
                    s.framework->SetVisualPrograms(std::move(programs));
                } catch (const std::exception& e) {
                    s.Log(std::string("scripts unavailable: ") + e.what());
                }
#if HKSR_DEVELOPMENT
                s.framework->SetModelObserver(
                    [](auto id, auto generation, auto domain, auto* entity, void* model, void* animator) {
                        hksr::framework::development::ObserveModel(id, generation, static_cast<int>(domain), entity,
                                                                   model, animator);
                    });
#endif
                s.runtime = RegisterRuntimeClient(std::move(client));
                started = true;
                s.Log("menu waiting for first official world frame; no bootstrap graphics device created");
            }
        }
        if (started) {
            s.layouts->Pump();
            if (s.action_sources)
                s.action_sources->Pump();
            s.ReadHttpSettings(); // bootstrap worker only; no network/file IO on official frame
            const auto status = s.runtime.Status();
            // Runtime availability and a prepared subscription can precede
            // Unity's first graphics device. Do not create our probe swapchain
            // concurrently with that initialization (including proxy hooks).
            // A delivered world frame is the host lifecycle boundary, not a
            // guessed startup delay. SDK/character service never waits for UI.
            if (!menu_attempted && !s.stop && status.phase == RuntimeHostPhase::Running && status.frames != 0) {
                menu_attempted = true;
                s.Log("menu bootstrap after official world frames=" + std::to_string(status.frames));
                try {
                    hksr::framework::ui::StartPresentHook(
                        [&s, last = std::string()](IDXGISwapChain* chain) mutable {
                            s.menu.Draw(chain, s.framework->Application(),
                                        [&s](bool requested) { s.framework->SetMenuMouse(requested); });
                            const auto error = s.menu.Error();
                            if (error != last) {
                                last = error;
                                s.Log("menu: " + error);
                            }
                        },
                        [&s](const std::string& text) { s.Log(text); });
                    s.Log("independent DXGI menu callback installed");
                } catch (const std::exception& e) {
                    hksr::framework::ui::StopPresentHook();
                    s.Log(std::string("menu unavailable: ") + e.what());
                }
            }
            if (status.phase != phase) {
                phase = status.phase;
                s.Log("SDK host phase=" + std::to_string(static_cast<int>(phase)));
                if (!status.preparation_error.empty())
                    s.Log(status.preparation_error);
                for (const auto& error : ReadRuntimeHostStatus().startup_errors)
                    s.Log(error);
                if (phase == RuntimeHostPhase::Running)
                    for (const auto& error : s.framework->Application().Snapshot().binding_errors)
                        s.Log("binding: " + error);
            }
            if (status.last_frame_error != last_frame_error) {
                last_frame_error = status.last_frame_error;
                if (!last_frame_error.empty())
                    s.Log("frame: " + last_frame_error);
            }
            if (phase == RuntimeHostPhase::Stopped || phase == RuntimeHostPhase::Failed)
                return;
        }
        s.FlushLog();
        WaitForSingleObject(s.wake, 250);
    }
}
DWORD WINAPI Bootstrap(void* module) noexcept {
    auto& s = State();
    try {
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCWSTR>(&Bootstrap), &self))
            throw std::runtime_error("cannot pin Framework module");
        std::wstring path(32768, L'\0');
        const auto length =
            GetModuleFileNameW(static_cast<HMODULE>(module), path.data(), static_cast<DWORD>(path.size()));
        if (!length || length >= path.size())
            throw std::runtime_error("cannot resolve Framework path");
        path.resize(length);
        s.root_dir = std::filesystem::path(path).parent_path();
        // Use .cfg so SRMI's recursive mod-INI loader cannot interpret UI settings.
        s.menu.ConfigurePreferences(s.root_dir / L"ui-settings.cfg");
        s.http_settings = s.root_dir / L"http-settings.cfg";
        auto asset_read_log = [&s](const auto& message) { s.Log(message); };
        s.menu.SetAssetReadLog(asset_read_log);
        s.layouts = std::make_shared<hksr::framework::LayoutIo>(s.root_dir / L"Layouts", asset_read_log);
#if HKSR_DEVELOPMENT
        s.control_requests = s.root_dir / L"DEVELOPMENT_COMMANDS.json";
#endif
        const auto log = s.root_dir / L"framework-runtime.log";
        s.log = _wfsopen(log.c_str(), L"w", _SH_DENYNO);
        s.Log("Standalone Framework process=" + std::to_string(GetCurrentProcessId()) +
              "; waiting for SDK inputs without Present");
#if HKSR_DEVELOPMENT
        s.Log("build=research; runtime inspection=independent DLL; development control enabled");
#else
        s.Log("build=runtime; runtime inspection not compiled");
#endif
        s.Log(std::string("version=") + HKSR_FRAMEWORK_DISPLAY_VERSION +
              "; sdk=" + hksr::api::build::sdk_display_version + " abi" +
              std::to_string(hksr::api::build::interface_generation));
        try {
            s.startup_diagnostics = hksr::api::ObserveRuntimeDiagnostics(
                [&s](const auto& event) { s.LogStartup(event); });
            s.Log("SDK startup diagnostics subscribed");
        } catch (const std::exception& error) {
            s.Log(std::string("startup diagnostics unavailable: ") + error.what());
        }
        Run();
        const auto preference = s.menu.FlushPreferences();
        if (!preference.empty())
            s.Log(preference);
    } catch (const std::exception& e) {
        s.Log(std::string("Framework bootstrap: ") + e.what());
    } catch (...) {
        s.Log("Framework bootstrap: unknown C++ failure");
    }
    if (s.http)
        s.http->Stop();
    hksr::framework::ui::StopPresentHook();
    s.menu.Stop();
    s.runtime.RequestStop();
    // RequestStop is asynchronous. Keep the writer alive until the producer's
    // last official frame has closed, then drain all accepted layout writes.
    ResetEvent(s.wake);
    if (s.layouts) {
        s.Log("stopping: waiting for official client closure and layout drain");
        while (!hksr::framework::detail::PumpStoppingLayouts(s.runtime.Status().phase, *s.layouts)) {
            s.FlushLog();
            WaitForSingleObject(s.wake, 250);
            ResetEvent(s.wake);
        }
        for (const auto& result : s.layouts->Take())
            if (!result.error.empty())
                s.Log("layout shutdown: " + result.error);
        const auto status = s.layouts->Status();
        s.Log("layout drain completed=" + std::to_string(status.completed) +
              " failed=" + std::to_string(status.failed));
    }
    s.startup_diagnostics = {};
    s.Log("Framework worker stopped");
    s.FlushLog();
    s.done = true;
    return 0;
}
}
extern "C" __declspec(dllexport) void __cdecl HksrFramework_RequestStop() {
    auto& s = State();
    s.stop = true;
    if (s.wake)
        SetEvent(s.wake);
}
extern "C" __declspec(dllexport) unsigned __cdecl HksrFramework_WorkerStopped() {
    return State().done ? 1u : 0u;
}
#if HKSR_DEVELOPMENT
extern "C"
    __declspec(dllexport) std::size_t __cdecl HksrFramework_ReadDevelopmentInputV1(char* output, std::size_t capacity) {
    try {
        const auto text = State().menu.InputState();
        if (output && capacity >= text.size())
            std::memcpy(output, text.data(), text.size());
        return text.size();
    } catch (...) {
        return 0;
    }
}
#endif
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void*) {
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    auto& s = State();
    s.wake = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!s.wake)
        return FALSE;
    const auto worker = CreateThread(nullptr, 0, Bootstrap, module, 0, nullptr);
    if (!worker) {
        CloseHandle(s.wake);
        s.wake = nullptr;
        return FALSE;
    }
    CloseHandle(worker);
    return TRUE;
}
