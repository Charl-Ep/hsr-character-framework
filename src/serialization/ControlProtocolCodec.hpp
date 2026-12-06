#pragma once
#include <hksr/framework/application/ApplicationService.hpp>
#include <cstdint>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>

namespace hksr::framework::protocol_codec {
using Json = nlohmann::json;

std::uint64_t ParseId(const Json& value);
unsigned ParseU32(const Json& value);
float ParseFiniteFloat(const Json& value);
std::string ParseNonEmptyText(const Json& value);
void RequireFields(const Json& value, std::initializer_list<const char*> names);
api::Position3 ParsePosition(const Json& value);
CharacterPlacement ParsePlacement(const Json& value);
ActionDomain ParseDomain(const Json& value);
const char* FormatDomain(ActionDomain value);

Json SerializeVector(api::Position3 value);
Json SerializeRotation(api::Rotation4 value);
Json SerializePose(CharacterPlacement value);
Json SerializeActor(const SceneCharacterStatus& character, bool include_dev_fields = false);
Json SerializeOperation(const OperationStatus& value);
Json SerializeRuntime(const ApplicationSnapshot& snapshot);
Json SerializeSources(const ApplicationSnapshot& snapshot);
Json SerializeSnapshot(const ApplicationSnapshot& snapshot, bool include_dev_fields = false);
Json SerializeCatalog(const ApplicationSnapshot& snapshot);
Json SerializeActions(const ApplicationSnapshot& snapshot, std::uint64_t character);
Json SerializeTasks(const ApplicationSnapshot& snapshot, std::uint64_t character);
Json SerializeReply(const CommandReply& reply);

// Returns std::nullopt if op is not a standard command so callers (e.g. dev
// bridge) can layer extra commands without duplicating standard parsing.
std::optional<CharacterCommand> TryParseStandardCommand(const Json& value);
} // namespace hksr::framework::protocol_codec
