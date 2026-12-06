#include <hksr/framework/expressions/ExpressionProfileRuntime.hpp>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace hksr;
namespace {
void Check(bool value, const char *message) {
    if (!value)
        throw std::runtime_error(message);
}
const char *File = R"({"format":"hksr.expression-poses","schema":1,"poses":[
 {"id":"smile","display_name":"Smile","brow":[{"clip":"brow","left_weight":0.5,"right_weight":1},{"clip":"brow","left_weight":0,"right_weight":1}],"eye":[],"mouth":[]}]})";
struct FakeState {
    int prepares = 0, binds = 0, sets = 0, resets = 0, seals = 0;
    int stages = 0;
    bool sealed = false, alive = true, fail_write = false;
};
struct Fake final : api::ActorExpressionProfile {
    FakeState &s;
    api::ExpressionProfileResult result;
    explicit Fake(FakeState &state) : s(state) {}
    api::ExpressionProfileResult Prepare(const api::ActorExpressionProfileInput &) override {
        ++s.prepares;
        result.phase = api::ExpressionProfilePhase::Prepared;
        result.available_poses = {"smile"};
        return result;
    }
    api::ExpressionProfileResult Bind(api::ExpressionProfileBinding) override {
        ++s.binds;
        s.sealed = false;
        result.phase = api::ExpressionProfilePhase::Ready;
        return result;
    }
    api::ExpressionProfileResult PrepareArt(void *) override {
        ++s.stages;
        return result;
    }
    api::ExpressionProfileResult Observe() override {
        result.native_attempted = result.native_returned = false;
        if (s.sealed)
            result.phase = api::ExpressionProfilePhase::Prepared;
        return result;
    }
    api::ExpressionProfileResult SetPose(const std::string &, float) override {
        ++s.sets;
        result.native_attempted = true;
        result.native_returned = !s.fail_write;
        result.phase =
            s.fail_write ? api::ExpressionProfilePhase::Uncertain : api::ExpressionProfilePhase::Ready;
        return result;
    }
    api::ExpressionProfileResult Reset(float) override {
        ++s.resets;
        result.native_attempted = result.native_returned = true;
        result.phase = api::ExpressionProfilePhase::Ready;
        return result;
    }
    void SealBeforeRelease(api::ModelBindingToken) override {
        ++s.seals;
        s.sealed = true;
    }
    void OwnerEnded() override {
        s.sealed = true;
    }
    api::ExpressionProfileResult Close() override {
        s.sealed = true;
        result.native_attempted = result.native_returned = false;
        result.phase = s.alive ? api::ExpressionProfilePhase::Closing : api::ExpressionProfilePhase::Closed;
        return result;
    }
};
api::ExpressionProfileBinding Binding(unsigned generation) {
    return {{reinterpret_cast<api::CharacterModelComponent *>(0x1234), generation},
            reinterpret_cast<void *>(0x2345),
            [] { return true; }};
}
void Parsing() {
    auto input = framework::ParseExpressionPoseFile(File);
    Check(input.native.poses.size() == 1 && input.native.poses[0].brow.size() == 2,
          "pose/ordered duplicate count");
    Check(input.native.poses[0].brow[1].left_weight == 0, "zero weight removed");
    const auto description = framework::ParseExpressionProfileDescription(
        R"({"graph_asset":"official.asset","poses":{"kind":"package","file":"expressions/poses.json"}})");
    Check(description.pose_file == "expressions/poses.json", "descriptor");
    bool failed = false;
    try {
        framework::ParseExpressionProfileDescription(
            R"({"graph_asset":"official.asset","poses":{"kind":"package","file":"../escape.json"}})");
    } catch (const std::exception &) {
        failed = true;
    }
    Check(failed, "package path escaped");
    failed = false;
    try {
        framework::ParseExpressionProfileDescription(
            R"({"graph_asset":"official.asset","poses":{"kind":"official","asset":"talk.asset","file":"mixed.json"}})");
    } catch (const std::exception &) {
        failed = true;
    }
    Check(failed, "mixed pose sources accepted");
    failed = false;
    try {
        framework::ParseExpressionPoseFile(
            R"({"format":"hksr.expression-poses","schema":1,"poses":[{"id":"x","brow":[{"clip":"c","left_weight":2,"right_weight":1}],"eye":[],"mouth":[]}]})");
    } catch (const std::exception &) {
        failed = true;
    }
    Check(failed, "invalid weight accepted");
}
void Runtime() {
    auto input =
        std::make_shared<framework::ExpressionProfileInput>(framework::ParseExpressionPoseFile(File));
    input->native.graph_asset = "official.asset";
    FakeState state;
    framework::ExpressionProfileRuntime runtime(input, std::make_unique<Fake>(state));
    std::string error;
    runtime.Service(Binding(1));
    Check(state.prepares == 1 && state.binds == 1 && state.resets == 0, "initial default caused Stop");
    Check(runtime.RequestPose("smile", .15f, error), "pose request");
    runtime.Service();
    Check(state.sets == 0 && state.seals == 0, "nullopt mutated binding");
    runtime.Service(Binding(1));
    runtime.Service(Binding(1));
    Check(state.sets == 1, "pose not applied exactly once");
    state.fail_write = true;
    runtime.RequestPose("smile", 0, error);
    runtime.Service(Binding(1));
    runtime.Service(Binding(1));
    Check(state.sets == 2, "uncertain write replayed");
    state.fail_write = false;
    runtime.RequestPose("smile", 0, error);
    runtime.Service(Binding(1));
    Check(state.sets == 3, "explicit user retry blocked");
    runtime.RequestDefault(0, error);
    runtime.Service(Binding(1));
    Check(state.resets == 1, "explicit default not sent");
    runtime.SealBeforeRelease(Binding(1).model);
    runtime.Service();
    Check(state.resets == 1 && state.sets == 3, "seal/observe wrote graph");
    runtime.Service(Binding(2));
    Check(state.resets == 1, "saved default on new epoch caused Stop");
    runtime.RequestPose("smile", 0, error);
    runtime.Service(Binding(2));
    runtime.SealBeforeRelease(Binding(2).model);
    runtime.Service(Binding(3));
    runtime.Service(Binding(3));
    Check(state.sets == 5, "saved pose not initialized once");
    const auto sets = state.sets, resets = state.resets;
    Check(!runtime.Close(), "live Art resources released");
    state.alive = false;
    Check(runtime.Close(), "resource drain failed after Art retired");
    Check(state.sets == sets && state.resets == resets, "automatic Close wrote graph");
}
void ExternalGraph() {
    const auto description = framework::ParseExpressionProfileDescription(R"({
        "graph":{"bundle":"expressions/emotion.bundle","asset":"assets/face.asset",
                 "animator":"head/face_rig","face":"Face","mask":"Face_Mask"},
        "poses":{"kind":"package","file":"expressions/poses.json"}})");
    Check(description.external_graph && description.graph_asset == "assets/face.asset" &&
              description.external_graph->face_path == "Face",
          "external graph resource and targets");
    bool failed = false;
    try {
        framework::ParseExpressionProfileDescription(R"({
          "graph":{"bundle":"../other.bundle","asset":"local","animator":"head","face":"Face"},
          "poses":{"kind":"package","file":"poses.json"}})");
    } catch (const std::exception &) {
        failed = true;
    }
    Check(failed, "external expression bundle escaped the package");
    auto input = std::make_shared<framework::ExpressionProfileInput>(framework::ParseExpressionPoseFile(File));
    input->native.graph_asset = description.graph_asset;
    input->native.external_graph = description.external_graph;
    FakeState state;
    framework::ExpressionProfileRuntime runtime(input, std::make_unique<Fake>(state));
    auto binding = Binding(1);
    runtime.PrepareArt(binding.private_art);
    Check(state.prepares == 1 && state.stages == 1 && state.binds == 0, "external graph staging order");
    runtime.Service(binding);
    std::string error;
    Check(runtime.RequestPose("smile", .15f, error), "external pose request");
    runtime.Service(binding);
    Check(state.prepares == 1 && state.binds == 1 && state.sets == 1, "external graph bind after Art adoption");
}
} // namespace
int main() try {
    Parsing();
    Runtime();
    ExternalGraph();
    std::cout << "Expression package and epoch lifecycle passed\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
