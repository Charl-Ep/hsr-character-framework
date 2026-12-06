#pragma once
#include <hksr/framework/expressions/ExpressionProfileRuntime.hpp>
#include <nlohmann/json.hpp>

namespace hksr::framework::expression_codec {
nlohmann::json Status(const ExpressionProfileStatus &);
}
