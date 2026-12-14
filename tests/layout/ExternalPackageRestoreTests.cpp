#include <hksr/framework/assets/LocatedPackageInputs.hpp>
#include <hksr/framework/character/SceneCharacters.hpp>
#include <hksr/framework/expressions/ExpressionProfile.hpp>
#include <hksr/framework/layout/LayoutController.hpp>
#include <hksr/framework/layout/LayoutStorage.hpp>
#include <hksr/framework/host/RuntimeServices.hpp>
#include <hksr/bindings/PresentationBindings.hpp>
#include <Windows.h>
#include <fstream>
#include <iostream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {
using namespace hksr::framework;
namespace api = hksr::api;
using Json = nlohmann::json;
void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
void Write(const std::filesystem::path &path, const std::string &bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}
std::string Read(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    Check(bool(input), "fixture read failed");
    return {(std::istreambuf_iterator<char>(input)), {}};
}
CatalogReaders Readers(bool *available = nullptr) {
    CatalogReaders readers;
    readers.characters = [available] {
        api::CharacterCatalog out;
        out.npcs.enumerated = out.players.enumerated = out.avatars.enumerated = true;
        if (!available || *available)
            out.npcs.rows = {{77, "npc/config", "npc/model"}, {1107, "girl/config", "girl/model"}};
        return out;
    };
    readers.document = [](api::ActionConfigKind kind, const std::string &path) {
        api::ActionConfigInput out;
        out.kind = kind;
        out.path = path;
        out.loaded = true;
        out.presentation = {path, {true, "Idle", {}}, {true, {}, {}}, {true, {}, {}}};
        return out;
    };
    return readers;
}
struct Harness {
    struct NoObjects final : api::ManagedObjects {
        api::ObjectResult NewStringUtf8(const char *) override { throw std::runtime_error("unexpected game call"); }
        api::ObjectResult AllocateObject(const char *, const char *) override { throw std::runtime_error("unexpected game call"); }
        api::ObjectResult ManagedType(const char *, const char *) override { throw std::runtime_error("unexpected game call"); }
    } objects;
    static api::PresentationBindings Bindings() {
        static int info;
        const auto retain = +[](void *, int, void *) -> int { throw std::runtime_error("unexpected retain"); };
        const auto target = +[](int, void *) -> void * { throw std::runtime_error("unexpected target"); };
        const auto release = +[](int, void *) { throw std::runtime_error("unexpected release"); };
        api::PresentationBindings out;
        out.references = {{reinterpret_cast<void *>(retain), &info}, {reinterpret_cast<void *>(target), &info},
                          {reinterpret_cast<void *>(release), &info}, {}, {}};
        return out;
    }
    RuntimeServices runtime{objects, std::make_unique<api::PresentationContext>(objects, Bindings())};
    CatalogBrowser catalog;
    SceneCharacters characters{CharacterSessionServices{}, SceneCharacters::Create{}};
    std::shared_ptr<LayoutIo> io;
    LayoutController controller;
    const SceneAddress scene{"map", 1};
    explicit Harness(const std::filesystem::path &root, bool *available = nullptr,
                     std::function<void(std::uint64_t)> removed = {})
        : catalog(Readers(available)), io(std::make_shared<LayoutIo>(root)),
        controller(characters, catalog, io, std::move(removed)) {}
    void Tick(unsigned count = 32) {
        for (unsigned i = 0; i < count; ++i) {
            io->Pump();
            controller.Advance(scene);
            catalog.Advance(0);
            // No World/manager means no native creation. Disabled logical
            // records exercise persistence independently of engine services.
            characters.Service({}, scene, runtime.Appearance(), {});
            controller.Capture(true);
        }
    }
    ~Harness() { controller.Close(); characters.Shutdown(); }
};
void Run() {
    const auto root = std::filesystem::temp_directory_path() /
        ("hksr-external-restore-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    Check(std::filesystem::create_directory(root), "fixture root already exists");
    struct Cleanup {
        std::filesystem::path root;
        ~Cleanup() {
            std::error_code error;
            const auto parent = std::filesystem::temp_directory_path(error);
            if (!error && root.is_absolute() && root.parent_path() == parent &&
                root.filename().u8string().find("hksr-external-restore-") == 0)
                std::filesystem::remove_all(root, error);
        }
    } cleanup{root};
    const auto file = root / "package" / std::filesystem::u8path(u8"\u5fcd\u91ce\u5fcd.json");
    Json package = {{"format", "hksr.character-package"}, {"schema", 2}, {"id", "shinobu-test"},
        {"display_name", "First file read"}, {"action_packages", {"missing.actions"}},
        {"source", {{"kind", "external"}, {"npc_id", 1107}, {"appearance", {
            {"template_prefab", "girl.prefab"}, {"character_config", "girl/config"},
            {"asset_directory", "assets"}, {"visual_root", "prefab"}}}}},
        {"presentation", {{"expression_profile", {{"graph_asset", "Girl.asset"},
            {"poses", {{"kind", "package"}, {"file", "poses.json"}}}}}}}};
    Write(file, package.dump());
    // A real CPU payload with a material-only role avoids introducing a native
    // Mesh/Renderer dependency into this controller test. The loader leaf's
    // separate test supplies and validates a complete binary Body mesh.
    Write(file.parent_path() / "assets" / "assets.json", R"({"format":"hksr.model-assets","schema":2,
        "material_source":"template","meshes":[],"material_only_roles":[{"renderer":"Face","slots":[0]}]})");
    const auto loaded = ReadLocatedPackage(file);
    SavedCharacter external;
    external.key = 91;
    external.source = loaded.locator;
    external.enabled = false;
    external.restore.expression_selection = ExpressionSelection{std::string("removed-pose"), .25f};
    external.restore.package_settings = {{"Bandage", false}, {"PinkSkirt", false}};
    NpcMotion requested;
    requested.package = NpcPackageSelection{"missing.actions", "missing-key"};
    external.action = requested;
    SavedCharacter ordinary;
    ordinary.key = 92;
    ordinary.source = BrowseNpc{77};
    ordinary.enabled = false;
    ordinary.look = {LookMode::Instance, external.key, {}};
    SceneLayout expected;
    expected.scene = "map";
    expected.characters = {external, ordinary};
    const auto layouts = root / "layouts";
    LayoutStorage storage(layouts);
    storage.SaveCurrent(expected);
    storage.SaveNamed("original", expected);

    {
        Harness first(layouts);
        first.controller.Advance(first.scene);
        first.Tick();
        const auto status = first.controller.Snapshot().maps.at("map");
        const auto ids = first.characters.Ids();
        Check(status.initialized && ids.size() == 2, "optional dependencies blocked logical model restoration");
        const auto &plan = first.characters.Plan(ids[0]);
        Check(plan.payload && plan.package.id == "shinobu-test" && plan.package_locator &&
              plan.package_locator->descriptor_file == loaded.locator.descriptor_file &&
              !plan.expression_profile && !plan.expression_error.empty(), "worker inputs/locator were not wired to Plan");
        Check(first.characters.Status(ids[1]).look.target == ids[0], "layout keys were not remapped");
        const auto saved = CaptureSceneLayout(first.characters, "map");
        Check(saved.characters[0].restore.expression_selection &&
              saved.characters[0].restore.expression_selection->pose == std::optional<std::string>{"removed-pose"},
              "missing profile erased the original expression key");
        Check(std::get<NpcMotion>(*saved.characters[0].action).package->action_key == "missing-key",
              "missing action package erased the original action key");
        first.characters.SetPlaybackRate(ids[1], 2);
        first.Tick();
        Check(storage.Current("map")->characters[1].restore.playback_rate == 2,
              "another actor's change was blocked by optional dependencies");
        Check(storage.Named("map", "original").characters[1].restore.playback_rate == 1,
              "automatic current save overwrote a named snapshot");
    }

    // A genuinely new controller/Catalog/registry/Io must reconstruct from the
    // changed files, rather than retaining any previous runtime/shared inputs.
    package["display_name"] = "Changed on disk";
    Write(file, package.dump());
    Write(file.parent_path() / "poses.json", R"({"format":"hksr.expression-poses","schema":1,
        "poses":[{"id":"remaining-pose","brow":[],"eye":[],"mouth":[]}]})");
    {
        Harness restarted(layouts);
        restarted.controller.Advance(restarted.scene);
        restarted.Tick();
        const auto ids = restarted.characters.Ids();
        Check(ids.size() == 2 && restarted.characters.Plan(ids[0]).package.display_name == "Changed on disk" &&
              restarted.characters.Plan(ids[0]).expression_profile &&
              restarted.characters.Plan(ids[0]).expression_profile->choices.size() == 1 &&
              restarted.characters.Plan(ids[0]).expression_profile->choices[0].id == "remaining-pose",
              "new controller did not load repaired/changed files");
        const auto saved = CaptureSceneLayout(restarted.characters, "map");
        Check(saved.characters[0].restore.expression_selection->pose == std::optional<std::string>{"removed-pose"} &&
              saved.characters[0].restore.expression_selection->transition_seconds == .25f,
              "absent pose key was silently replaced by a current choice/default");
        Check(saved.characters[0].restore.package_settings == external.restore.package_settings,
              "package settings were lost during external actor layout restoration");
        Check(restarted.characters.CaptureRestoreState(ids[1]).playback_rate == 2,
              "ordinary actor state did not survive fresh restoration");
    }

    const auto current_file = layouts / "map-map" / "current.json";
    const auto named_file = layouts / "map-map" / "snapshots" / "layout-original.json";
    const auto current_bytes = Read(current_file), named_bytes = Read(named_file);
    const auto withheld = file.parent_path() / "withheld.json";
    std::filesystem::rename(file, withheld);
    {
        Harness missing(layouts);
        CharacterPlan prior;
        prior.package.npc_id = 77;
        prior.source_intent = BrowseNpc{77};
        const auto previous = missing.characters.Add("map", prior);
        missing.characters.SetEnabled(previous, false);
        missing.controller.Advance(missing.scene);
        missing.Tick();
        auto state = missing.controller.Snapshot().maps.at("map");
        Check(!state.initialized && !state.error.empty() && missing.characters.Contains(previous) &&
              !missing.characters.Status(previous).deleting && missing.characters.Ids().size() == 1,
              "missing package deleted an existing actor or accepted an incomplete layout");
        Check(Read(current_file) == current_bytes && Read(named_file) == named_bytes,
              "missing package damaged saved records");

        std::filesystem::rename(withheld, file);
        package["id"] = "wrong-package";
        Write(file, package.dump());
        missing.controller.Execute({LayoutOperation::RetryCurrent}, "map", 1);
        missing.Tick();
        Check(!missing.controller.Snapshot().maps.at("map").initialized &&
              missing.characters.Contains(previous) && !missing.characters.Status(previous).deleting &&
              Read(current_file) == current_bytes, "identity mismatch was not protected before old actor removal");

        package["id"] = "shinobu-test";
        Write(file, package.dump());
        missing.controller.Execute({LayoutOperation::RetryCurrent}, "map", 2);
        missing.Tick();
        Check(missing.controller.Snapshot().maps.at("map").initialized &&
              missing.characters.Ids().size() == 2 && !missing.characters.Contains(previous),
              "repaired package was not truly reloaded and installed on explicit retry");
        Check(Read(named_file) == named_bytes, "retry modified a named snapshot");
    }

    // An existing public lifecycle boundary deterministically refuses Add:
    // shut down the registry after old actors are marked for removal. This
    // exercises uncommitted-install/retry protection without a fault-injection
    // API; it does not claim a failure after multiple successful Add calls.
    for (bool accept_by_save : {false, true}) {
        const auto location = root / (accept_by_save ? "accept-save" : "accept-keep");
        bool available = true;
        Harness pending(location, &available);
        pending.controller.Advance(pending.scene);
        pending.Tick();
        CharacterPlan prior;
        prior.package.npc_id = 77;
        prior.source_intent = BrowseNpc{77};
        const auto id = pending.characters.Add("map", prior);
        pending.characters.SetEnabled(id, false);
        pending.Tick();
        LayoutStorage files(location);
        SceneLayout target;
        target.scene = "map";
        target.characters = {ordinary};
        target.characters[0].look = {};
        files.SaveNamed("replacement", target);
        const auto before = Read(location / "map-map/current.json");
        pending.controller.Execute({LayoutOperation::Load, "replacement"}, "map", 3);
        for (unsigned step = 0; step < 40; ++step) {
            pending.io->Pump();
            pending.controller.Advance(pending.scene);
            pending.catalog.Advance(0);
            if (pending.controller.Snapshot().maps.at("map").phase == LayoutPhase::Removing)
                break;
        }
        Check(pending.controller.Snapshot().maps.at("map").phase == LayoutPhase::Removing,
              "fixture did not reach the real removal boundary");
        pending.characters.Shutdown();
        pending.characters.Service({}, pending.scene, pending.runtime.Appearance(), {});
        pending.controller.Advance(pending.scene);
        Check(!pending.controller.Snapshot().maps.at("map").error.empty(), "closed registry did not refuse Add");
        available = false;
        pending.catalog.Request(true);
        pending.controller.Execute({LayoutOperation::RetryCurrent}, "map", 4);
        pending.Tick();
        Check(pending.controller.Snapshot().maps.at("map").initialized &&
              !pending.controller.Snapshot().maps.at("map").error.empty() &&
              Read(location / "map-map/current.json") == before,
              "retry preflight failure cleared uncommitted-layout protection");
        pending.controller.Execute({LayoutOperation::Save, "bad/name"}, "map", 5);
        pending.Tick();
        Check(Read(location / "map-map/current.json") == before, "failed Save accepted the uncommitted map");
        pending.controller.Execute({accept_by_save ? LayoutOperation::Save : LayoutOperation::KeepCurrent,
                                    accept_by_save ? "accepted" : ""}, "map", 6);
        pending.Tick();
        Check(files.Current("map")->characters.empty(), "explicit acceptance did not resume current saving");
        Check(files.Named("map", "replacement").characters.size() == 1,
              "explicit acceptance damaged the requested named snapshot");
    }

    {
        const auto location = root / "removal-callback";
        unsigned notifications = 0;
        Harness interrupted(location, nullptr, [&](std::uint64_t) {
            if (++notifications == 1)
                throw std::runtime_error("fixture removal notification failed once");
        });
        interrupted.controller.Advance(interrupted.scene);
        interrupted.Tick();
        CharacterPlan old;
        old.package.npc_id = 77;
        old.source_intent = BrowseNpc{77};
        interrupted.characters.SetEnabled(interrupted.characters.Add("map", old), false);
        const auto kept = interrupted.characters.Add("map", old);
        interrupted.characters.SetEnabled(kept, false);
        interrupted.Tick();
        LayoutStorage files(location);
        SceneLayout target;
        target.scene = "map";
        target.characters = {ordinary};
        target.characters[0].look = {};
        files.SaveNamed("replacement", target);
        const auto before = Read(location / "map-map/current.json");
        const auto named = Read(location / "map-map/snapshots/layout-replacement.json");
        interrupted.controller.Execute({LayoutOperation::Load, "replacement"}, "map", 7);
        interrupted.Tick();
        Check(notifications == 1 && interrupted.characters.Ids().size() == 1 &&
              interrupted.characters.Contains(kept) && !interrupted.characters.Status(kept).deleting &&
              Read(location / "map-map/current.json") == before &&
              Read(location / "map-map/snapshots/layout-replacement.json") == named,
              "failure during old actor removal captured a partial map");
        interrupted.controller.Execute({LayoutOperation::RetryCurrent}, "map", 8);
        interrupted.Tick();
        Check(notifications == 2 && files.Current("map")->characters.size() == 1 &&
              !interrupted.characters.Contains(kept) &&
              interrupted.controller.Snapshot().maps.at("map").error.empty() &&
              Read(location / "map-map/snapshots/layout-replacement.json") == named,
              "explicit retry did not finish the interrupted replacement");
    }
}
}
int main() {
    try { Run(); }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
    std::cout << "external package logical restoration tests passed; no native creation\n";
}
