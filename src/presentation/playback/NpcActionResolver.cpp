#include <hksr/framework/presentation/playback/NpcActionResolver.hpp>
#include <set>
#include <stdexcept>

namespace hksr::framework {
unsigned ResolveNpcAction(const NpcActionPhase& definition, const api::NpcMotionSources& source) {
    std::set<unsigned> ids;
    for (const auto& row : source.index.motions.rows)
        if (row.indexed_name == definition.indexed_name && row.id)
            ids.insert(row.id);
    if (ids.size() != 1)
        throw std::runtime_error(ids.empty() ? "NPC package action is absent from this FreeStyle index"
                                             : "NPC package action has ambiguous source IDs");
    const auto id = *ids.begin();
    const api::NpcMotionRow* selected = nullptr;
    for (const auto& row : source.motions)
        if (row.id == id) {
            if (selected)
                throw std::runtime_error("NPC source row is duplicated");
            selected = &row;
        }
    if (!selected || !selected->start_path.available || !selected->loop_path.available)
        throw std::runtime_error("NPC package action body resource references are unavailable");
    if (selected->start_path.value != definition.start_path || selected->loop_path.value != definition.loop_path)
        throw std::runtime_error("NPC package action body resources differ from this source");
    return id; // Official index membership supports inherited/shared source rows.
}
}
