#include "../../tools/DevelopmentControl.hpp"
#include <nlohmann/json.hpp>
#include <chrono>
#include <cstring>
#include <fstream>
#include <thread>
#include <hksr/framework/expressions/ExpressionProfile.hpp>

namespace {
using namespace hksr::framework;
using namespace hksr::research;
using Json = nlohmann::json;
void CheckAt(bool value, int line) {
    if (!value)
        throw std::runtime_error("external package control test failed at line " + std::to_string(line));
}
#define Check(value) CheckAt((value), __LINE__)
void Write(const std::filesystem::path &path, const void *data, std::size_t bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary);
    stream.write(static_cast<const char *>(data), static_cast<std::streamsize>(bytes));
    stream.close();
    Check(bool(stream));
}
void TextFile(const std::filesystem::path &path, const std::string &text) {
    Write(path, text.data(), text.size());
}
template <class T> void Values(const std::filesystem::path &path, std::initializer_list<T> data) {
    Write(path, data.begin(), data.size() * sizeof(T));
}
Json Descriptor() {
    return {{"format", "hksr.character-package"},
            {"schema", 1},
            {"id", "same-id"},
            {"display_name", "Fixture"},
            {"source",
             {{"kind", "external"},
              {"npc_id", 77},
              {"appearance",
               {{"template_prefab", "Fixture.prefab"},
                {"character_config", "Fixture.json"},
                {"asset_directory", "assets"},
                {"blendshape", "none"}}}}}};
}
void ProfileFiles(const std::filesystem::path &file) {
    auto descriptor = Descriptor();
    descriptor["schema"] = 2;
    descriptor["source"]["appearance"]["visual_root"] = "prefab";
    descriptor["presentation"] = {
        {"expression_profile",
         {{"graph_asset", "Girl.asset"}, {"poses", {{"kind", "package"}, {"file", "poses.json"}}}}}};
    TextFile(file, descriptor.dump());
    TextFile(file.parent_path() / "poses.json", R"({"format":"hksr.expression-poses","schema":1,"poses":[
        {"id":"smile","display_name":"Smile","brow":[{"clip":"Brow","left_weight":0.2,"right_weight":0.3}],"eye":[],"mouth":[]} ]})");
}
void PackageFiles(const std::filesystem::path &descriptor) {
    TextFile(descriptor, Descriptor().dump());
    const auto assets = descriptor.parent_path() / "assets";
    TextFile(assets / "assets.json", Json{{"format", "chara-placement.template-overlay-assets-v1"},
                                          {"material_source", "template"},
                                          {"meshes", Json::array({{{"renderer", "Body"},
                                                                   {"directory", "mesh"},
                                                                   {"vertex_count", 1},
                                                                   {"index_count", 3},
                                                                   {"bone_paths", {"Root"}},
                                                                   {"submeshes", {3}}}})}}
                                         .dump());
    const auto mesh = assets / "mesh";
    Values<float>(mesh / "position.buf", {1, 2, 3});
    Values<float>(mesh / "normal.buf", {0, 1, 0});
    Values<float>(mesh / "tangent.buf", {1, 0, 0, 1});
    Values<std::uint8_t>(mesh / "color.buf", {255, 254, 253, 252});
    Values<float>(mesh / "uv0.buf", {0.25f, 0.75f});
    const BoneWeights weight{{1, 0, 0, 0}, {0, 0, 0, 0}};
    Write(mesh / "bone-weights.buf", &weight, sizeof(weight));
    Values<std::uint16_t>(mesh / "indices.buf", {0, 0, 0});
    Values<float>(mesh / "bindposes.buf", {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
}
// A complete one-slot CPMAT02 fixture, including a four-byte texture payload.
void PackageTexture(const std::filesystem::path &descriptor) {
    const auto assets = descriptor.parent_path() / "assets";
    std::ifstream stream(assets / "assets.json");
    auto manifest = Json::parse(stream);
    stream.close();
    manifest.erase("material_source");
    manifest["materials"] = "materials.bin";
    TextFile(assets / "assets.json", manifest.dump());
    std::string strings;
    auto name = [&](const char *value) {
        const auto offset = static_cast<std::uint32_t>(strings.size());
        const auto length = static_cast<std::uint32_t>(std::strlen(value));
        strings.append(value, length + 1);
        return std::pair<std::uint32_t, std::uint32_t>{offset, length};
    };
    const auto texture = name("pixel"), payload = name("textures/pixel.bin"), material = name("body"),
               shader = name("fixture/shader"), property = name("_MainTex");
    std::vector<std::uint8_t> bytes(228 + strings.size(), 0);
    auto u32 = [&](std::size_t offset, std::uint32_t value) {
        std::memcpy(bytes.data() + offset, &value, 4);
    };
    auto f32 = [&](std::size_t offset, float value) { std::memcpy(bytes.data() + offset, &value, 4); };
    auto text = [&](std::size_t offset, const auto &value) {
        u32(offset, value.first);
        u32(offset + 4, value.second);
    };
    std::memcpy(bytes.data(), "CPMAT02\0", 8);
    u32(8, 2);
    u32(12, 1);
    u32(16, 1);
    u32(24, 1);
    u32(28, static_cast<std::uint32_t>(strings.size()));
    text(32, texture);
    text(40, payload);
    u32(48, 1);
    u32(52, 1);
    u32(56, 4);
    u32(60, 1);
    u32(72, 1);
    u32(92, 4);
    text(140, material);
    text(148, shader);
    u32(168, 1);
    u32(172, 2000);
    text(176, property);
    u32(188, 4);
    f32(212, 1);
    f32(216, 1);
    std::memcpy(bytes.data() + 228, strings.data(), strings.size());
    Write(assets / "materials.bin", bytes.data(), bytes.size());
    Values<std::uint8_t>(assets / "textures/pixel.bin", {23, 47, 89, 255});
}
struct Harness {
    struct Pending {
        CharacterCommand command;
        ApplicationService::ReplySink reply;
    };
    ApplicationSnapshot snapshot;
    std::vector<Pending> pending;
    unsigned reads = 0;
    bool post_failure = false;
    std::shared_ptr<const ModelAssetInput> next_payload;
    DevelopmentControl::Services Ports() {
        DevelopmentControl::Services ports;
        ports.post = [&](CharacterCommand command, auto reply) {
            if (post_failure)
                throw std::runtime_error("post rejected");
            pending.push_back({std::move(command), std::move(reply)});
            return static_cast<std::uint64_t>(pending.size());
        };
        ports.snapshot = [&] { return snapshot; };
        ports.read_external_package = [&](const auto &descriptor) {
            ++reads;
            return LoadedExternalPackage{descriptor, ParseCharacterPackage(Descriptor().dump()),
                                         next_payload};
        };
        return ports;
    }
    void Reply(std::size_t index, bool accepted, std::uint64_t source = 0) {
        CommandReply value;
        value.serial = index + 1;
        value.accepted = accepted;
        value.source_request = source;
        if (!accepted)
            value.error = "fixture rejection";
        auto callback = std::move(pending.at(index).reply);
        pending[index].command = RequestCatalog{}; // simulate released application command ownership
        callback(value);
    }
    void Ready(std::uint64_t id, SourceRequestPhase phase = SourceRequestPhase::Ready) {
        auto catalog = snapshot.catalog ? std::make_shared<CatalogSnapshot>(*snapshot.catalog)
                                        : std::make_shared<CatalogSnapshot>();
        auto source = std::make_shared<SourceRequestStatus>();
        source->id = id;
        source->phase = phase;
        source->input = ParseCharacterPackage(Descriptor().dump());
        catalog->sources[id] = std::move(source);
        snapshot.catalog = std::move(catalog);
    }
};
void Submit(DevelopmentControl &control, const std::string &id, Json commands, unsigned pid = 42) {
    control.Submit(Json{{"format", "hksr.development-commands"},
                        {"process_id", pid},
                        {"request_id", id},
                        {"commands", std::move(commands)}}
                       .dump());
}
std::vector<Json> Drain(DevelopmentControl &control) {
    std::vector<Json> rows;
    for (const auto &row : control.Drain())
        rows.push_back(Json::parse(row));
    return rows;
}
Json Load(const std::filesystem::path &file) {
    return Json::array({{{"op", "source_external"}, {"path", file.u8string()}}});
}
Json Create(std::uint64_t source) {
    return Json::array({{{"op", "create"}, {"source_request", std::to_string(source)}, {"near_player", true}}});
}
} // namespace

void TestExternalPackageControl() {
    using namespace hksr::framework;
    using namespace hksr::research;
    namespace fs = std::filesystem;
    const auto temporary_root = fs::canonical(fs::temp_directory_path());
    const auto folder =
        temporary_root / ("hksr-external-control-" +
                          std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Check(folder.is_absolute() && folder.parent_path() == temporary_root && fs::create_directory(folder));
    struct Cleanup {
        fs::path path, root;
        ~Cleanup() {
            if (!path.is_absolute() || path.parent_path() != root)
                return;
            std::error_code error;
            fs::remove_all(path, error);
        }
    } cleanup{folder, temporary_root};
    const auto file = folder / "package" / "character.json";
    PackageFiles(file);
    auto real = ReadExternalPackage(file);
    Check(real.descriptor == fs::canonical(file) && real.package.id == "same-id");
    Check(real.payload->meshes.at(0).positions.at(0)[1] == 2 && real.payload->meshes[0].colors[0][1] == 254);
    PackageTexture(file);
    real = ReadExternalPackage(file);
    Check(real.payload->materials.materials.size() == 1 && real.payload->materials.textures.size() == 1);
    Check(real.payload->texture_payloads.at(0) == std::vector<std::uint8_t>({23, 47, 89, 255}));
    ProfileFiles(file);
    real = ReadExternalPackage(file);
    Check(real.package.appearance->visual_root == AppearanceRoot::Prefab && real.expression_profile &&
          real.expression_profile->native.poses.size() == 1 && real.expression_error.empty());
    TextFile(file.parent_path() / "poses.json", "{invalid");
    real = ReadExternalPackage(file);
    Check(real.payload && !real.expression_profile && !real.expression_error.empty());
    TextFile(file, Descriptor().dump());
    auto rejected = [&](const auto &path, const char *stage) {
        bool failed = false;
        try {
            ReadExternalPackage(path);
        } catch (const ExternalPackageReadError &error) {
            failed = error.stage == stage;
        }
        Check(failed);
    };
    rejected(fs::path("relative.json"), "descriptor_path");
    rejected(folder, "descriptor_path");
    rejected(folder / "absent.json", "descriptor_path");
    fs::remove(file.parent_path() / "assets/textures/pixel.bin");
    rejected(file, "payload_load");
    auto official = Descriptor();
    official["source"]["kind"] = "official";
    official["source"]["appearance"].erase("asset_directory");
    TextFile(file, official.dump());
    rejected(file, "descriptor_parse");
    TextFile(file, "{broken");
    rejected(file, "descriptor_parse");
    PackageFiles(file);

    // Production file port through transport, not only an injected prebuilt payload.
    ProfileFiles(file);
    Harness real_host;
    auto real_ports = real_host.Ports();
    real_ports.read_external_package = [](const auto &path) { return ReadExternalPackage(path); };
    DevelopmentControl real_control(42, std::move(real_ports));
    Submit(real_control, "real-load", Load(file));
    Check(real_host.pending.size() == 1 &&
          std::holds_alternative<PrepareSource>(real_host.pending[0].command));
    real_host.Reply(0, true, 501);
    const auto loaded = Drain(real_control);
    Check(loaded.back()["external"]["registered"] == true && loaded.back()["external"]["mesh_count"] == 1);
    real_host.snapshot.prepared = true;
    real_host.snapshot.scene = SceneAddress{"map-A", 1};
    real_host.Ready(501);
    Submit(real_control, "real-create", Create(501));
    const auto &loaded_create = std::get<AddPreparedCharacter>(real_host.pending.back().command);
    Check(loaded_create.payload->meshes.at(0).positions.at(0)[0] == 1 && !loaded_create.transient);
    Check(loaded_create.expression_profile && loaded_create.expression_profile->choices[0].id == "smile" &&
          loaded_create.expression_error.empty());
    Drain(real_control);
    PackageTexture(file);
    fs::remove(file.parent_path() / "assets/textures/pixel.bin");
    auto bad_read = Load(file);
    bad_read.push_back({{"op", "snapshot"}});
    Submit(real_control, "real-error", bad_read);
    const auto failed_read = Drain(real_control);
    Check(failed_read.size() == 2 && failed_read[0]["stage"] == "payload_load" &&
          failed_read[1]["event"] == "snapshot" && real_host.pending.size() == 2);
    PackageFiles(file);

    Harness host;
    auto first = std::make_shared<ModelAssetInput>(), second = std::make_shared<ModelAssetInput>();
    host.next_payload = first;
    DevelopmentControl control(42, host.Ports());
    Submit(control, "one", Load(file));
    host.next_payload = second;
    Submit(control, "two", Load(file));
    Check(host.reads == 2 && host.pending.size() == 2);
    Drain(control);
    // Same-id descriptors with reversed callbacks keep their distinct inputs.
    std::thread replies([&] {
        host.Reply(1, true, 12);
        host.Reply(0, true, 11);
    });
    replies.join();
    auto rows = Drain(control);
    Check(rows.size() == 2 && rows[0]["source_request"] == "12" && rows[1]["external"]["registered"] == true);

    // No worker Ready/scene gate: the formal service resolves current state.
    // Omitted/false/true transient values retain the original command semantics.
    host.Ready(11, SourceRequestPhase::Failed);
    for (const auto &transient : {Json(), Json(false), Json(true)}) {
        auto wire = Create(11);
        if (!transient.is_null())
            wire[0]["transient"] = transient;
        Submit(control, "ordinary-create-" + transient.dump(), wire);
        const auto &command = std::get<AddPreparedCharacter>(host.pending.back().command);
        Check(command.payload == first && command.transient == (transient == Json(true)) &&
              command.scene.empty() && command.near_player);
        Check(Drain(control)[0]["event"] == "queued");
    }
    Submit(control, "create-two", Create(12));
    Check(std::get<AddPreparedCharacter>(host.pending.back().command).payload == second);
    Drain(control);
    auto placed = Create(11);
    placed[0]["near_player"] = false;
    placed[0]["placement"] = {{"position", {{"x", 1}, {"y", 2}, {"z", 3}}},
                              {"rotation", {{"x", 0}, {"y", 0}, {"z", 0}, {"w", 1}}}};
    Submit(control, "placed", placed);
    Check(std::get<AddPreparedCharacter>(host.pending.back().command).placement.position.z == 3);
    Drain(control);
    auto malformed = Create(11);
    malformed[0]["transient"] = "true";
    Submit(control, "bad-transient", malformed);
    Check(Drain(control)[0]["event"] == "command_error");
    Submit(control, "unregistered", Create(99));
    Check(!std::get<AddPreparedCharacter>(host.pending.back().command).payload);
    Drain(control);
    const Json replace = {{"op", "replace_source"}, {"character", "7"}, {"source_request", "11"}};
    Submit(control, "ordinary-replace", Json::array({replace}));
    const auto &replacement = std::get<ReplacePreparedCharacter>(host.pending.back().command);
    Check(replacement.id == 7 && replacement.payload == first);
    Drain(control);
    const auto reads = host.reads;
    Submit(control, "one", Load(folder / "other.json"));
    Check(Drain(control)[0]["event"] == "duplicate_ignored" && host.reads == reads);
    Submit(control, "wrong-pid", Load(file), 43);
    Check(Drain(control)[0]["event"] == "request_error" && host.reads == reads);

    const Json retry = {{"op", "retry_source"}, {"source_request", 11}};
    const Json release = {{"op", "release_source"}, {"source_request", 11}};
    host.post_failure = true;
    Submit(control, "release-post-fails", Json::array({release}));
    Check(Drain(control)[0]["event"] == "command_error");
    host.post_failure = false;
    Submit(control, "ordinary-retry", Json::array({retry}));
    const auto retry_index = host.pending.size() - 1;
    Check(std::get<RetrySource>(host.pending.back().command).request == 11);
    Drain(control);
    Submit(control, "release-pending", Json::array({release}));
    const auto release_index = host.pending.size() - 1;
    Drain(control);
    // Pending release retains data; it does not become a transport operation lock.
    Submit(control, "create-during-release", Create(11));
    const auto retained_create = host.pending.size() - 1;
    Check(std::get<AddPreparedCharacter>(host.pending.back().command).payload == first);
    Drain(control);
    Submit(control, "replace-during-release", Json::array({replace}));
    Check(std::get<ReplacePreparedCharacter>(host.pending.back().command).payload == first);
    Drain(control);
    Submit(control, "retry-during-release", Json::array({retry}));
    const auto retry_after_release = host.pending.size() - 1;
    Drain(control);
    Submit(control, "duplicate-release-pending", Json::array({release}));
    const auto repeated_release = host.pending.size() - 1;
    Check(Drain(control)[0]["event"] == "queued");
    // Reverse reply processing: the retry context keeps data after old-ID release.
    host.Reply(release_index, true);
    host.Reply(retry_index, true, 13);
    rows = Drain(control);
    Check(rows[0]["external"]["payload_retained"] == false && rows[1]["external"]["registered"] == true);
    host.Reply(retry_after_release, false);
    host.Reply(repeated_release, true);
    Drain(control);
    Submit(control, "retried-create", Create(13));
    Check(std::get<AddPreparedCharacter>(host.pending.back().command).payload == first &&
          host.reads == reads);
    Drain(control);
    Check(std::get<AddPreparedCharacter>(host.pending[retained_create].command).payload == first);
    Submit(control, "released-create", Create(11));
    Check(!std::get<AddPreparedCharacter>(host.pending.back().command).payload);
    Drain(control); // Formal Plan will reject a released source, rather than a transport whitelist.

    Submit(control, "snapshot", Json::array({{{"op", "snapshot"}}}));
    const auto entries = Drain(control)[0]["snapshot"]["external_sources"];
    Check(!entries.contains("11") && entries.contains("12") && entries.contains("13") &&
          !entries["13"].contains("releasing") && !entries["13"].contains("usable"));
    const auto before_unsupported = host.pending.size();
    Submit(control, "old-fork-removed", Json::array({{{"op", "create_external"}, {"source_request", 13}}}));
    Check(Drain(control)[0]["event"] == "command_error" && host.pending.size() == before_unsupported);

    // Weak observations verify ID-local CPU ownership across retry and release.
    {
        Harness ownership;
        ownership.next_payload = std::make_shared<const ModelAssetInput>();
        std::weak_ptr<const ModelAssetInput> retained = ownership.next_payload;
        DevelopmentControl lifetime(42, ownership.Ports());
        Submit(lifetime, "lifetime-source", Load(file));
        ownership.next_payload.reset();
        ownership.Reply(0, true, 71);
        Drain(lifetime);
        Check(!retained.expired());
        const Json release_owned = Json::array({{{"op", "release_source"}, {"source_request", 71}}});
        Submit(lifetime, "release-rejected", release_owned);
        Drain(lifetime);
        ownership.Reply(1, false);
        Drain(lifetime);
        Check(!retained.expired());
        Submit(lifetime, "lifetime-retry", Json::array({{{"op", "retry_source"}, {"source_request", 71}}}));
        Submit(lifetime, "lifetime-release", release_owned);
        Drain(lifetime);
        ownership.Reply(3, true);
        Drain(lifetime);
        Check(!retained.expired()); // pending retry owns input even though old ID is gone
        ownership.Reply(2, true, 72);
        Drain(lifetime);
        Check(!retained.expired());
        Submit(lifetime, "release-retry-id",
               Json::array({{{"op", "release_source"}, {"source_request", 72}}}));
        Drain(lifetime);
        ownership.Reply(4, true);
        Drain(lifetime);
        Check(retained.expired());
        ownership.next_payload = std::make_shared<const ModelAssetInput>();
        retained = ownership.next_payload;
        Submit(lifetime, "prepare-rejected", Load(file));
        ownership.next_payload.reset();
        ownership.Reply(5, false);
        Drain(lifetime);
        Check(retained.expired());
    }
    // Synchronous replies do not depend on Post returning its serial first.
    auto synchronous = host.Ports();
    synchronous.post = [](auto, auto reply) {
        CommandReply result;
        result.accepted = true;
        result.source_request = 91;
        reply(result);
        return 999;
    };
    DevelopmentControl sync(42, std::move(synchronous));
    Submit(sync, "sync", Load(file));
    Check(Drain(sync)[0]["external"]["registered"] == true);
    ApplicationService::ReplySink late;
    auto late_ports = host.Ports();
    late_ports.post = [&](auto, auto reply) {
        late = std::move(reply);
        return 1;
    };
    {
        DevelopmentControl temporary(42, std::move(late_ports));
        Submit(temporary, "late", Load(file));
    }
    CommandReply late_result;
    late_result.accepted = true;
    late_result.source_request = 98;
    late(late_result);
}
