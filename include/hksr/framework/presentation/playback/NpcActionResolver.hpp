#pragma once
#include <hksr/framework/assets/NpcActionPackage.hpp>
#include <hksr/animation/OfficialCatalog.hpp>

namespace hksr::framework {
// No game calls. The caller supplies this epoch's owned FreeStyle projection.
unsigned ResolveNpcAction(const NpcActionPhase&, const api::NpcMotionSources&);
}
