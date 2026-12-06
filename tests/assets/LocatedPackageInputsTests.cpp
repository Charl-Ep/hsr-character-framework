#include <hksr/framework/assets/LocatedPackageInputs.hpp>
#include <hksr/framework/expressions/ExpressionProfile.hpp>
#include <Windows.h>
#include <array>
#include <fstream>
#include <iostream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <vector>

namespace {
using namespace hksr::framework;
using Json = nlohmann::json;
void Check(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
void Text(const std::filesystem::path &file, const std::string &text) {
    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
}
std::string Text(const std::filesystem::path &file) {
    std::ifstream stream(file, std::ios::binary);
    Check(bool(stream), "fixture file unavailable");
    return {(std::istreambuf_iterator<char>(stream)), {}};
}
template<class T> void Binary(const std::filesystem::path &file, const std::vector<T> &values) {
    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    stream.write(reinterpret_cast<const char *>(values.data()),
                 static_cast<std::streamsize>(values.size() * sizeof(T)));
}
template<class F> std::string Error(F call) {
    try { call(); }
    catch (const std::exception &error) { return error.what(); }
    throw std::runtime_error("expected a package read failure");
}
void Run() {
    const auto root = std::filesystem::temp_directory_path() /
        ("hksr-located-inputs-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    Check(std::filesystem::create_directory(root), "fixture directory already exists");
    struct Cleanup {
        std::filesystem::path root;
        ~Cleanup() {
            std::error_code error;
            const auto parent = std::filesystem::temp_directory_path(error);
            if (!error && root.is_absolute() && root.parent_path() == parent &&
                root.filename().u8string().find("hksr-located-inputs-") == 0)
                std::filesystem::remove_all(root, error);
        }
    } cleanup{root};
    const auto directory = root / std::filesystem::u8path(u8"\u5fcd\u91ce\u5fcd \u7d20\u6750");
    const auto mesh = directory / "assets" / "body";
    std::filesystem::create_directories(mesh);
    const auto descriptor = directory / "character.json";
    Json package = {{"format", "hksr.character-package"}, {"schema", 2},
        {"id", "shinobu-test"}, {"display_name", "Test"},
        {"source", {{"kind", "external"}, {"npc_id", 1107},
            {"appearance", {{"template_prefab", "official.prefab"}, {"character_config", "official.json"},
                            {"asset_directory", "assets"}, {"visual_root", "prefab"}}}}},
        {"presentation", {{"expression_profile", {{"graph_asset", "Girl.asset"},
            {"poses", {{"kind", "package"}, {"file", "poses.json"}}}}}}},
        {"actions_file", "actions/npc-actions.json"}};
    Text(descriptor, package.dump());
    Text(directory / "assets" / "assets.json", R"({"format":"hksr.model-assets","schema":2,
        "material_source":"template","meshes":[{"renderer":"Body","directory":"body",
        "vertex_count":3,"index_count":3,"bone_paths":["Root"],"submeshes":[3]}]})");
    std::vector<std::array<float, 3>> positions{{{0,0,0}}, {{1,0,0}}, {{0,1,0}}};
    Binary(mesh / "position.buf", positions);
    Binary(mesh / "normal.buf", std::vector<std::array<float,3>>(3, {0,0,1}));
    Binary(mesh / "tangent.buf", std::vector<std::array<float,4>>(3, {1,0,0,1}));
    Binary(mesh / "color.buf", std::vector<std::array<std::uint8_t,4>>(3, {255,128,128,77}));
    Binary(mesh / "uv0.buf", std::vector<std::array<float,2>>{{{0,0}}, {{1,0}}, {{0,1}}});
    BoneWeights weight{};
    weight.weights[0] = 1;
    Binary(mesh / "bone-weights.buf", std::vector<BoneWeights>(3, weight));
    Binary(mesh / "indices.buf", std::vector<std::uint16_t>{0,1,2});
    Binary(mesh / "bindposes.buf", std::vector<std::array<float,16>>{{
        {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}}});

    // A missing optional profile does not discard the actual loaded Body mesh.
    const auto original_descriptor = Text(descriptor);
    auto first = [&] {
        struct RestoreCwd {
            std::filesystem::path previous;
            ~RestoreCwd() {
                std::error_code error;
                std::filesystem::current_path(previous, error);
            }
        } restore_cwd{std::filesystem::current_path()};
        std::filesystem::current_path(root);
        return ReadLocatedPackage(std::filesystem::relative(descriptor, root));
    }();
    Check(first.locator.descriptor_file == std::filesystem::canonical(descriptor).u8string(),
          "initial relative/Unicode selection did not retain canonical absolute UTF-8 path");
    Check(first.locator.expected_package_id == "shinobu-test" && first.inputs.model &&
          first.inputs.model->meshes.size() == 1 && !first.inputs.expression &&
          !first.inputs.expression_error.empty() && !first.inputs.local_actions &&
          !first.inputs.local_actions_error.empty(), "missing profile/actions suppressed model input");
    Check(Text(descriptor) == original_descriptor, "worker modified descriptor");
    Check(first.inputs.model->meshes.front().positions == positions, "mesh bytes were not loaded");

    Text(directory / "poses.json", "not JSON");
    std::filesystem::create_directories(directory / "actions");
    Text(directory / "actions" / "npc-actions.json", "{broken");
    auto malformed_profile = ReadLocatedPackage(descriptor, "shinobu-test");
    Check(malformed_profile.inputs.model && !malformed_profile.inputs.expression_error.empty() &&
          !malformed_profile.inputs.local_actions_error.empty(),
          "bad profile/actions became a package source error");
    Text(directory / "poses.json", R"({"format":"hksr.expression-poses","schema":1,
        "poses":[{"id":"smile","brow":[],"eye":[],"mouth":[]}]})");
    Text(directory / "actions" / "npc-actions.json", R"({"format":"hksr.npc-action-package","schema":1,
        "id":"shinobu-test","display_name":"Shinobu",
        "actions":{"attack1":{"indexed_name":"Attack1","look_at":false,
            "expected_body":{"start_path":"Attack1.fbx","loop_path":"StandBy.fbx"}}}})");
    auto loaded = ReadLocatedPackage(descriptor, first.locator.expected_package_id);
    Check(loaded.inputs.expression && loaded.inputs.expression->choices.size() == 1 &&
          loaded.inputs.expression->choices[0].id == "smile" && loaded.inputs.expression_error.empty() &&
          loaded.inputs.local_actions && loaded.inputs.local_actions->id == "shinobu-test" &&
          !loaded.inputs.local_actions->actions.at("attack1").look_at &&
          loaded.inputs.local_actions_error.empty(),
          "profile/actions did not reload from repaired file");

    // Fresh reads consume changed files; old immutable CPU payloads are retained.
    positions[0][0] = .125f;
    Binary(mesh / "position.buf", positions);
    auto fresh = ReadLocatedPackage(std::filesystem::u8path(first.locator.descriptor_file), "shinobu-test");
    Check(fresh.inputs.model->meshes[0].positions[0][0] == .125f &&
          first.inputs.model->meshes[0].positions[0][0] == 0 &&
          fresh.inputs.model != first.inputs.model, "worker reused stale in-memory payload");

    // Identity must fail before trying an intentionally absent payload directory.
    package["source"]["appearance"]["asset_directory"] = "missing-assets";
    Text(descriptor, package.dump());
    Check(Error([&] { ReadLocatedPackage(descriptor, "different-package"); }).find("package_identity:") == 0,
          "identity mismatch was not checked before payload IO");
    Check(Error([&] { ReadLocatedPackage(descriptor, "shinobu-test"); }).find("package_inputs:") == 0,
          "bad payload did not report its own stage");
    Check(Error([&] { ReadLocatedPackage(directory); }).find("descriptor_path:") == 0,
          "directory accepted as descriptor");
    Check(Error([&] { ReadLocatedPackage(directory / "gone.json"); }).find("descriptor_path:") == 0,
          "missing descriptor accepted");
    Check(Error([&] { ReadLocatedPackage({}); }).find("descriptor_path:") == 0, "empty path accepted");
    auto embedded_nul = descriptor.native();
    embedded_nul.push_back(std::filesystem::path::value_type{});
    embedded_nul += std::filesystem::path("ignored").native();
    Check(Error([&] { ReadLocatedPackage(std::filesystem::path(embedded_nul)); }).find("descriptor_path:") == 0,
          "embedded NUL path accepted");
    Check(Error([&] { ReadLocatedPackage(descriptor, ""); }).find("descriptor_path:") == 0,
          "empty expected identity accepted");
    Text(descriptor, "broken");
    Check(Error([&] { ReadLocatedPackage(descriptor); }).find("descriptor_parse:") == 0,
          "malformed descriptor did not report parse stage");
    Check(Text(descriptor) == "broken", "failure modified source file");
}
}
int main() {
    try { Run(); }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
    std::cout << "located package worker tests passed\n";
}
