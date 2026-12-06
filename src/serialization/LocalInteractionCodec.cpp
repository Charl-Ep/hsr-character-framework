#include <hksr/framework/character/LocalInteraction.hpp>
#include <cmath>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>

namespace hksr::framework {
namespace {
using Json = nlohmann::json;
using std::string;

void CheckKeys(const Json& object, std::initializer_list<const char*> allowed, const char* context) {
    if (!object.is_object())
        throw std::invalid_argument(string("local interaction ") + context + " must be an object");
    const std::set<string> keys(allowed.begin(), allowed.end());
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!keys.count(it.key()))
            throw std::invalid_argument(string("unknown local interaction ") + context + " field: " + it.key());
}
string Text(const Json& object, const char* key) {
    auto value = object.value(key, string{});
    if (value.find('\0') != string::npos)
        throw std::invalid_argument(string("null character in local interaction ") + key);
    return value;
}
float Distance(const Json& object, const char* key, float fallback) {
    const auto value = object.value(key, fallback);
    if (!std::isfinite(value) || value < 0)
        throw std::invalid_argument(string("invalid local interaction ") + key);
    return value;
}
NpcPackageSelection Action(const Json& object) {
    CheckKeys(object, {"package", "key"}, "action");
    auto package = Text(object, "package"), key = Text(object, "key");
    if (package.empty() || key.empty())
        throw std::invalid_argument("an interaction action needs a package and key");
    return {std::move(package), std::move(key)};
}
LocalInteractionCue Cue(const Json& object) {
    CheckKeys(object, {"action", "sound", "expression", "event"}, "cue");
    LocalInteractionCue value;
    if (object.contains("action"))
        value.action = Action(object.at("action"));
    value.sound = Text(object, "sound");
    value.expression = Text(object, "expression");
    value.event = Text(object, "event");
    return value;
}
void CheckEvent(const LocalInteraction& interaction, const LocalInteractionCue& cue) {
    if (!cue.event.empty() && !interaction.events.count(cue.event))
        throw std::invalid_argument("unknown local interaction event: " + cue.event);
}
}
LocalInteraction ParseLocalInteraction(std::string_view json) {
    const auto object = Json::parse(json.begin(), json.end());
    CheckKeys(object,
              {"enter_distance", "exit_distance", "label_height", "look_at_player", "nameplate", "nameplate_icon",
               "prompt", "start", "enter", "exit", "events", "dialogue"},
              "root");
    LocalInteraction out;
    out.distance_set = object.contains("enter_distance") || object.contains("exit_distance");
    out.enter_distance = Distance(object, "enter_distance", out.enter_distance);
    out.exit_distance = Distance(object, "exit_distance", out.exit_distance);
    if (out.enter_distance <= 0 || out.exit_distance < out.enter_distance)
        throw std::invalid_argument("local interaction needs 0 < enter_distance <= exit_distance");
    out.label_height = Distance(object, "label_height", out.label_height);
    out.look_at_player_set = object.contains("look_at_player");
    out.look_at_player = object.value("look_at_player", false);
    out.nameplate = Text(object, "nameplate");
    out.nameplate_icon = Text(object, "nameplate_icon");
    out.prompt = Text(object, "prompt");
    out.start = Text(object, "start");
    out.enter = Cue(object.value("enter", Json::object()));
    out.exit = Cue(object.value("exit", Json::object()));
    const auto events = object.value("events", Json::object());
    if (!events.is_object())
        throw std::invalid_argument("local interaction events must be an object");
    for (auto it = events.begin(); it != events.end(); ++it) {
        auto cue = Cue(it.value());
        if (!cue.event.empty())
            throw std::invalid_argument("a local event can play a cue directly");
        out.events.emplace(it.key(), std::move(cue));
    }
    CheckEvent(out, out.enter);
    CheckEvent(out, out.exit);
    const auto dialogue = object.value("dialogue", Json::object());
    if (!dialogue.is_object())
        throw std::invalid_argument("local dialogue must be an object");
    for (auto it = dialogue.begin(); it != dialogue.end(); ++it) {
        CheckKeys(it.value(), {"text", "cue", "choices"}, "dialogue node");
        LocalDialogueNode node;
        node.text = Text(it.value(), "text");
        node.cue = Cue(it.value().value("cue", Json::object()));
        if (it.key().empty() || node.text.empty())
            throw std::invalid_argument("local dialogue node needs an identity and text");
        CheckEvent(out, node.cue);
        const auto options = it.value().value("choices", Json::array());
        if (!options.is_array())
            throw std::invalid_argument("local dialogue choices must be an array");
        for (const auto& option : options) {
            CheckKeys(option, {"label", "next", "requires_flag", "set_flag", "cue"}, "dialogue choice");
            LocalDialogueChoice choice{Text(option, "label"), Text(option, "next"), Text(option, "requires_flag"),
                                       Text(option, "set_flag"), Cue(option.value("cue", Json::object()))};
            if (choice.label.empty() || (!choice.next.empty() && !dialogue.contains(choice.next)))
                throw std::invalid_argument("local dialogue choice needs a label and a valid next node");
            CheckEvent(out, choice.cue);
            node.choices.push_back(std::move(choice));
        }
        out.dialogue.emplace(it.key(), std::move(node));
    }
    if ((!out.dialogue.empty() || !out.start.empty()) && !out.dialogue.count(out.start))
        throw std::invalid_argument("local dialogue start node is absent");
    return out;
}
}
