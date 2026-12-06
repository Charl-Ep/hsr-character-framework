#include "HttpProtocol.hpp"
#include "../serialization/ControlProtocolCodec.hpp"
#include <set>
#include <stdexcept>

namespace hksr::framework::http {
std::uint64_t Id(const Json& value) {
    return protocol_codec::ParseId(value);
}
CharacterCommand Command(const Json& value) {
    if (auto parsed = protocol_codec::TryParseStandardCommand(value))
        return std::move(*parsed);
    throw std::invalid_argument("unknown command op");
}
Json Reply(const CommandReply& r) {
    return protocol_codec::SerializeReply(r);
}
Json Snapshot(const ApplicationSnapshot& s) {
    return protocol_codec::SerializeSnapshot(s, false);
}
Json Catalog(const ApplicationSnapshot& s) {
    return protocol_codec::SerializeCatalog(s);
}
Json Actions(const ApplicationSnapshot& s, std::uint64_t character) {
    return protocol_codec::SerializeActions(s, character);
}
Json Tasks(const ApplicationSnapshot& snapshot, std::uint64_t id) {
    return protocol_codec::SerializeTasks(snapshot, id);
}
std::string Cursor(const ApplicationCursor& c) {
    return c.stream + ":" + std::to_string(c.sequence);
}
ApplicationCursor ParseCursor(const std::string& text) {
    const auto split = text.find(':');
    if (split != 32 || text.size() <= 33)
        throw std::invalid_argument("invalid event cursor");
    for (std::size_t i = 0; i < split; ++i)
        if (!((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f')))
            throw std::invalid_argument("invalid event cursor");
    return {text.substr(0, split), Id(text.substr(split + 1))};
}
Json Updates(const ApplicationUpdates& u) {
    Json out = {{"cursor", Cursor(u.changes.cursor)}, {"reset", u.changes.reset}};
    if (u.changes.reset) {
        out["snapshot"] = Snapshot(u.snapshot);
        return out;
    }
    std::set<std::uint64_t> actors, operations;
    bool runtime = false, catalog = false, inspection = false;
    for (const auto& c : u.changes.events) {
        actors.insert(c.characters.begin(), c.characters.end());
        operations.insert(c.operations.begin(), c.operations.end());
        runtime = runtime || c.runtime;
        catalog = catalog || c.catalog;
        inspection = inspection || c.inspection;
    }
    out["characters"] = Json::object();
    out["operations"] = Json::object();
    for (const auto id : actors) {
        Json value = nullptr;
        for (const auto& c : u.snapshot.characters)
            if (c.id == id) {
                value = protocol_codec::SerializeActor(c, false);
                break;
            }
        out["characters"][std::to_string(id)] = std::move(value);
    }
    for (const auto id : operations) {
        const auto found = u.snapshot.operations.entries.find(id);
        out["operations"][std::to_string(id)] =
            found == u.snapshot.operations.entries.end() ? Json(nullptr) : protocol_codec::SerializeOperation(found->second);
    }
    if (runtime)
        out["runtime"] = protocol_codec::SerializeRuntime(u.snapshot);
    if (catalog)
        out["sources"] = protocol_codec::SerializeSources(u.snapshot);
    out["catalog_changed"] = catalog;
    out["actions_changed"] = catalog || inspection;
    return out;
}
std::string Event(const ApplicationUpdates& u) {
    return "id: " + Cursor(u.changes.cursor) + "\nevent: " + (u.changes.reset ? "reset" : "update") +
           "\ndata: " + Updates(u).dump(-1, ' ', false, Json::error_handler_t::replace) + "\n\n";
}
} // namespace hksr::framework::http
