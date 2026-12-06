#include "ExpressionProfileCodec.hpp"

namespace hksr::framework::expression_codec {
nlohmann::json Status(const ExpressionProfileStatus &value) {
    using Json = nlohmann::json;
    const char *phase = "unknown";
    switch (value.native.phase) {
    case api::ExpressionProfilePhase::Empty:
        phase = "empty";
        break;
    case api::ExpressionProfilePhase::Prepared:
        phase = "prepared";
        break;
    case api::ExpressionProfilePhase::Waiting:
        phase = "waiting";
        break;
    case api::ExpressionProfilePhase::Ready:
        phase = "ready";
        break;
    case api::ExpressionProfilePhase::Uncertain:
        phase = "uncertain";
        break;
    case api::ExpressionProfilePhase::Failed:
        phase = "failed";
        break;
    case api::ExpressionProfilePhase::Closing:
        phase = "closing";
        break;
    case api::ExpressionProfilePhase::Closed:
        phase = "closed";
        break;
    }
    Json out = {{"phase", phase},
                {"revision", std::to_string(value.revision)},
                {"applied_revision", std::to_string(value.applied_revision)},
                {"requested_default", value.requested_default},
                {"requested_pose", value.requested_pose},
                {"native_attempted", value.native.native_attempted},
                {"native_returned", value.native.native_returned},
                {"pending_models", value.native.pending_models},
                {"errors", value.native.errors},
                {"closing", value.closing},
                {"closed", value.closed},
                {"persistence", "process_memory"},
                {"choices", Json::array()}};
    for (const auto &choice : value.choices)
        out["choices"].push_back({{"id", choice.id}, {"display_name", choice.display_name}});
    return out;
}
} // namespace hksr::framework::expression_codec
