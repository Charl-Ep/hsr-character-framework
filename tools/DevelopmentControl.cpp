#include "DevelopmentControl.hpp"
#include "DevelopmentProtocol.hpp"
#include "../src/serialization/ControlProtocolCodec.hpp"
#include "../src/serialization/VisualCodec.hpp"
#include <climits>
#include <stdexcept>

namespace hksr::research {
using Json = nlohmann::json;
using namespace framework;
using namespace framework::protocol_codec;

namespace {
Json ExternalInput(const LoadedExternalPackage& input) {
    return {{"descriptor", input.descriptor.u8string()},
            {"package_id", input.package.id},
            {"mesh_count", input.payload->meshes.size()},
            {"texture_count", input.payload->texture_payloads.size()},
            {"expression_profile_loaded", bool(input.expression_profile)},
            {"expression_error", input.expression_error},
            {"local_actions_loaded", bool(input.local_actions)},
            {"local_actions_error", input.local_actions_error}};
}

Json DevelopmentSnapshot(const ApplicationSnapshot& source, bool include_catalog, bool include_actions) {
    auto out = SerializeSnapshot(source, true);
    if (include_catalog)
        out["catalog"] = SerializeCatalog(source);
    if (include_actions) {
        auto& actor_actions = out["character_actions"] = Json::object();
        for (const auto& c : source.characters)
            actor_actions[std::to_string(c.id)] = SerializeActions(source, c.id);
    }
    return out;
}
} // namespace

CharacterCommand ParseDevelopmentCommand(const Json& input) {
    const auto op = ParseNonEmptyText(input.at("op"));
    if (auto standard = TryParseStandardCommand(input))
        return std::move(*standard);

    // Development-only commands layered on top of the canonical HTTP command schema.
    if (op == "camera_presentations") {
        RequireFields(input, {"op", "enabled"});
        return SetCameraPresentations{input.at("enabled").get<bool>()};
    }
    if (op == "create_direct") {
        RequireFields(input, {"op", "source_request", "scene", "placement", "near_player", "player_world_offset",
                              "task_catalog", "transient", "direct_visual"});
        AddPreparedCharacter value;
        value.source_request = ParseId(input.at("source_request"));
        value.scene = input.value("scene", std::string());
        value.near_player = input.value("near_player", true);
        value.transient = input.value("transient", true);
        if (input.contains("direct_visual")) {
            const auto& direct = input.at("direct_visual");
            RequireFields(direct, {"freestyle_character", "freestyle_config"});
            value.direct_visual = DirectVisualSource{ParseNonEmptyText(direct.at("freestyle_character")),
                                                     ParseNonEmptyText(direct.at("freestyle_config"))};
            value.transient = true;
        }
        if (input.contains("task_catalog")) {
            value.task_catalog = ParseNonEmptyText(input.at("task_catalog"));
            value.transient = true;
        }
        if (input.contains("placement"))
            value.placement = ParsePlacement(input.at("placement"));
        if (input.contains("player_world_offset"))
            value.player_world_offset = ParsePosition(input.at("player_world_offset"));
        return value;
    }
    const auto id = ParseId(input.at("character"));
    if (op == "observe") {
        RequireFields(input, {"op", "character"});
        return ObserveCharacter{id};
    }
    if (!id)
        throw std::invalid_argument("character must identify a framework-owned entry");
    if (op == "controllers") {
        RequireFields(input, {"op", "character"});
        return ReadCharacterControllerActions{id};
    }
    if (op == "local_interaction") {
        RequireFields(input, {"op", "character", "creation", "revision", "choice", "close"});
        LocalInteractionChoice value{id, ParseId(input.at("creation")), ParseId(input.at("revision"))};
        if (input.contains("choice"))
            value.choice = static_cast<std::size_t>(ParseId(input.at("choice")));
        value.close = input.value("close", false);
        return value;
    }
    if (op == "state" || op == "free_state") {
        RequireFields(input, {"op", "character", "domain", "name", "layer", "normalized_time", "blend"});
        const auto domain = ParseDomain(input.at("domain"));
        const auto name = ParseNonEmptyText(input.at("name"));
        const auto layer = ParseU32(input.value("layer", Json(0)));
        if (layer > INT_MAX)
            throw std::invalid_argument("layer exceeds int32");
        const auto progress = ParseFiniteFloat(input.value("normalized_time", Json(0)));
        if (op == "free_state")
            return SelectCharacterAction{
                id, {domain, FreeStyleState{name, ParseFiniteFloat(input.value("blend", Json(0))), progress}}};
        return SelectCharacterAction{id, {domain, AnimatorState{name, static_cast<int>(layer), progress}}};
    }
    throw std::invalid_argument("unsupported development command: " + op);
}

struct DevelopmentControl::Replies {
    enum class ExternalAction { None, Prepare, Retry, Release };
    struct External {
        ExternalAction action = ExternalAction::None;
        std::string op, stage;
        std::uint64_t source = 0;
        std::shared_ptr<const LoadedExternalPackage> input;
    };
    struct Completed {
        std::string request;
        std::size_t index;
        CommandReply value;
        External external;
    };
    using Record = std::variant<Json, Completed>;
    std::mutex mutex;
    std::vector<Record> rows;
};

DevelopmentControl::DevelopmentControl(unsigned process, Services services)
    : replies_(std::make_shared<Replies>()), services_(std::move(services)), process_(process) {}

void DevelopmentControl::Submit(const std::string& text) {
    if (text.find_first_not_of(" \t\r\n") == std::string::npos)
        return;
    std::string id;
    auto emit = [this](Json row) {
        std::lock_guard<std::mutex> lock(replies_->mutex);
        replies_->rows.push_back(std::move(row));
    };
    try {
        const auto input = Json::parse(text);
        RequireFields(input, {"format", "process_id", "request_id", "commands"});
        if (input.at("format") != "hksr.development-commands")
            throw std::invalid_argument("unknown command format");
        if (ParseU32(input.at("process_id")) != process_)
            throw std::invalid_argument("request targets a different process; not replayed");
        id = ParseNonEmptyText(input.at("request_id"));
        if (!seen_.insert(id).second) {
            emit({{"request_id", id}, {"event", "duplicate_ignored"}});
            return;
        }
        const auto& commands = input.at("commands");
        if (!commands.is_array())
            throw std::invalid_argument("commands must be an array");
        for (std::size_t i = 0; i < commands.size(); ++i) {
            Replies::External external;
            std::string descriptor;
            try {
                const auto& row = commands[i];
                const auto op = ParseNonEmptyText(row.at("op"));
                if (op == "snapshot") {
                    RequireFields(row, {"op", "catalog", "actions"});
                    auto snapshot =
                        DevelopmentSnapshot(services_.snapshot(), row.value("catalog", false), row.value("actions", false));
                    auto& sources = snapshot["external_sources"] = Json::object();
                    for (const auto& [source, entry] : external_sources_) {
                        auto item = ExternalInput(*entry);
                        item["payload_retained"] = true;
                        sources[std::to_string(source)] = std::move(item);
                    }
                    emit({{"request_id", id}, {"index", i}, {"event", "snapshot"}, {"snapshot", std::move(snapshot)}});
                    continue;
                }
                if (op == "visual_inputs") {
                    RequireFields(row, {"op", "character", "targets", "choices", "anchors"});
                    const auto character = ParseId(row.at("character"));
                    if (!character)
                        throw std::invalid_argument("visual input requires an instance ID");
                    VisualProgramParameters parameters;
                    const auto targets = row.value("targets", Json::object());
                    if (!targets.is_object())
                        throw std::invalid_argument("visual targets must be an object");
                    for (auto it = targets.begin(); it != targets.end(); ++it) {
                        const auto target = ParseId(it.value());
                        if (it.key().empty() || it.key() == "Caster" || it.key().find('\0') != std::string::npos ||
                            !target)
                            throw std::invalid_argument("visual target requires an alias and positive instance ID");
                        parameters.targets.emplace(it.key(), target);
                    }
                    parameters.choices = row.value("choices", Json::object()).get<std::map<std::string, std::string>>();
                    parameters.anchors = visual_codec::SpatialAnchors(row.value("anchors", Json::object()));
                    if (!services_.visual_inputs)
                        throw std::logic_error("visual input control unavailable");
                    services_.visual_inputs(character, std::move(parameters));
                    emit({{"request_id", id},
                          {"index", i},
                          {"event", "visual_inputs_set"},
                          {"character", std::to_string(character)},
                          {"applies", "next_program_action"}});
                    continue;
                }
                if (op == "visual_signal") {
                    RequireFields(row, {"op", "character", "generation", "intent", "name"});
                    const auto character = ParseId(row.at("character"));
                    VisualProgramSignal signal{ParseId(row.at("generation")), ParseId(row.at("intent")),
                                               ParseNonEmptyText(row.at("name"))};
                    if (!character || !signal.generation || !signal.intent)
                        throw std::invalid_argument("visual signal requires instance, generation, intent and name");
                    if (!services_.visual_signal)
                        throw std::logic_error("visual signal control unavailable");
                    services_.visual_signal(character, std::move(signal));
                    emit({{"request_id", id},
                          {"index", i},
                          {"event", "visual_signal_queued"},
                          {"character", std::to_string(character)}});
                    continue;
                }
                auto queue = replies_;
                auto command = [&]() -> CharacterCommand {
                    if (op == "source_external") {
                        external.op = op;
                        external.stage = "descriptor_path";
                        RequireFields(row, {"op", "path"});
                        descriptor = ParseNonEmptyText(row.at("path"));
                        const auto path = std::filesystem::u8path(descriptor);
                        if (!path.is_absolute())
                            throw std::invalid_argument("external descriptor requires an absolute path");
                        if (!services_.read_external_package)
                            throw std::logic_error("external package reading unavailable");
                        external.input =
                            std::make_shared<const LoadedExternalPackage>(services_.read_external_package(path));
                        if (!external.input->payload || external.input->package.source != SourceKind::External ||
                            !external.input->package.appearance)
                            throw std::logic_error("external reader returned incomplete package input");
                        external.action = Replies::ExternalAction::Prepare;
                        external.stage = "source_prepare";
                        return PrepareSource{external.input->package};
                    }
                    if (op == "reload_npc_action_packages") {
                        RequireFields(row, {"op"});
                        if (!services_.read_npc_action_packages)
                            throw std::invalid_argument(
                                "NPC action package reload requires its worker reader and no arguments");
                        return PublishNpcActionPackages{services_.read_npc_action_packages()};
                    }
                    if (op == "reload_tasks") {
                        RequireFields(row, {"op"});
                        if (!services_.read_task_catalogs)
                            throw std::logic_error("task catalog loading unavailable");
                        return PublishTaskCatalogs{services_.read_task_catalogs()};
                    }
                    auto value = ParseDevelopmentCommand(row);
                    std::visit(
                        [&](auto& typed) {
                            using T = std::decay_t<decltype(typed)>;
                            if constexpr (std::is_same_v<T, AddPreparedCharacter> ||
                                          std::is_same_v<T, ReplacePreparedCharacter>) {
                                const auto found = external_sources_.find(typed.source_request);
                                if (found != external_sources_.end()) {
                                    typed.payload = found->second->payload;
                                    typed.expression_profile = found->second->expression_profile;
                                    typed.expression_error = found->second->expression_error;
                                    typed.local_actions = found->second->local_actions;
                                    typed.local_actions_error = found->second->local_actions_error;
                                    typed.package_locator = found->second->package_locator;
                                }
                            } else if constexpr (std::is_same_v<T, RetrySource> || std::is_same_v<T, ReleaseSource>) {
                                const auto found = external_sources_.find(typed.request);
                                if (found != external_sources_.end()) {
                                    external.op = op;
                                    external.source = typed.request;
                                    external.input = found->second;
                                    if constexpr (std::is_same_v<T, RetrySource>) {
                                        external.action = Replies::ExternalAction::Retry;
                                        external.stage = "source_retry";
                                    } else {
                                        external.action = Replies::ExternalAction::Release;
                                        external.stage = "source_release";
                                    }
                                }
                            }
                        },
                        value);
                    return value;
                }();
                const auto serial =
                    services_.post(std::move(command), [queue, id, i, external](const CommandReply& reply) {
                        std::lock_guard<std::mutex> lock(queue->mutex);
                        queue->rows.emplace_back(Replies::Completed{id, i, reply, external});
                    });
                Json queued = {{"request_id", id}, {"index", i}, {"event", "queued"}, {"serial", std::to_string(serial)}};
                if (!external.op.empty()) {
                    queued["op"] = external.op;
                    queued["stage"] = external.stage;
                    queued["source_request"] = std::to_string(external.source);
                }
                emit(std::move(queued));
            } catch (const std::exception& e) {
                Json error = {{"request_id", id}, {"index", i}, {"event", "command_error"}, {"error", e.what()}};
                if (!external.op.empty()) {
                    error["op"] = external.op;
                    const auto* read = dynamic_cast<const ExternalPackageReadError*>(&e);
                    error["stage"] = read ? read->stage : external.stage;
                    error["source_request"] = std::to_string(external.source);
                    if (!descriptor.empty())
                        error["descriptor"] = descriptor;
                    if (external.input)
                        error["package_id"] = external.input->package.id;
                }
                emit(std::move(error));
            }
        }
    } catch (const std::exception& e) {
        emit({{"request_id", id}, {"event", "request_error"}, {"error", e.what()}});
    }
}

std::vector<std::string> DevelopmentControl::Drain() {
    std::vector<Replies::Record> rows;
    {
        std::lock_guard<std::mutex> lock(replies_->mutex);
        rows.swap(replies_->rows);
    }
    std::vector<std::string> result;
    result.reserve(rows.size());
    for (const auto& record : rows)
        result.push_back(std::visit(
            [this](const auto& row) -> std::string {
                using T = std::decay_t<decltype(row)>;
                if constexpr (std::is_same_v<T, Json>)
                    return row.dump();
                else {
                    const auto& reply = row.value;
                    Json out = SerializeReply(reply);
                    out["request_id"] = row.request;
                    out["index"] = row.index;
                    out["event"] = "command_reply";
                    const auto& external = row.external;
                    if (external.input) {
                        auto details = ExternalInput(*external.input);
                        std::uint64_t source_id = external.source;
                        if ((external.action == Replies::ExternalAction::Prepare ||
                             external.action == Replies::ExternalAction::Retry) &&
                            reply.source_request) {
                            const auto inserted = external_sources_.emplace(reply.source_request, external.input);
                            if (!inserted.second && inserted.first->second != external.input)
                                out["external_error"] = "external source registration ID collision";
                            source_id = reply.source_request;
                            details["registered"] = inserted.second && reply.accepted;
                        }
                        if (external.action == Replies::ExternalAction::Release && reply.accepted) {
                            const auto found = external_sources_.find(external.source);
                            if (found != external_sources_.end() && found->second == external.input)
                                external_sources_.erase(found);
                        }
                        details["source_request"] = std::to_string(source_id);
                        details["payload_retained"] = external_sources_.count(source_id) != 0;
                        out["external"] = std::move(details);
                        out["op"] = external.op;
                        out["stage"] = external.stage;
                    }
                    return out.dump();
                }
            },
            record));
    return result;
}
} // namespace hksr::research
