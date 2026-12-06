#pragma once
#include <hksr/framework/character/CharacterPlan.hpp>
#include <hksr/framework/character/SceneAddress.hpp>
#include <hksr/framework/layout/LayoutState.hpp>
#include <hksr/framework/layout/LayoutIo.hpp>
#include <hksr/framework/catalog/CatalogBrowser.hpp>
#include <chrono>

namespace hksr::framework {
// Official-frame policy. IO runs through a value mailbox; source preparation,
// ownership drainage and reconstruction stay on their existing official paths.
class LayoutController {
  public:
    LayoutController(SceneCharacters&, CatalogBrowser&, std::shared_ptr<LayoutIo>,
                     std::function<void(std::uint64_t)> removed = {});
    void Advance(const std::optional<SceneAddress>&);
    void Capture(bool force = false); // call after instance service, BEFORE Shutdown disables entries
    void Execute(const LayoutCommand&, const std::string& scene, std::uint64_t command);
    bool Replacing(const std::string&) const;
    LayoutSnapshot Snapshot() const;
    void Close();

  private:
    enum class RestorePhase { Reading, Preparing, Removing, Applying, Ready, Failed, Recovering };
    struct Map {
        MapLayoutStatus status;
        RestorePhase phase = RestorePhase::Reading;
        std::uint64_t io = 0;
        std::optional<SceneLayout> incoming;
        std::map<std::uint64_t, LocatedPackageInputs> packages;
        bool install_incomplete = false;
        std::shared_ptr<const SceneLayout> captured;
        std::vector<std::uint64_t> sources, old, added;
        std::vector<CharacterPlan> plans;
        std::vector<std::optional<PlacedAction>> actions;
        std::vector<bool> plan_ready;
        std::vector<std::shared_ptr<const SourceRequestStatus>> action_views;
    };
    void Begin(Map&, SceneLayout, std::map<std::uint64_t, LocatedPackageInputs> = {});
    void Prepare(Map&);
    void Install(Map&);
    void ObserveApplied(Map&);
    void Release(Map&);
    void Fail(Map&, std::string);
    void AcceptWorking(Map&);
    void CaptureMap(const std::string&, Map&);
    SceneCharacters& characters_;
    CatalogBrowser& catalog_;
    std::shared_ptr<LayoutIo> io_;
    std::function<void(std::uint64_t)> removed_;
    bool closed_ = false;
    std::map<std::string, Map> maps_;
    std::string current_;
    std::chrono::steady_clock::time_point captured_at_{};
    mutable LayoutSnapshot published_;
};
}
