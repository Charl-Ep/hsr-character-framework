#include "Menu.hpp"
#include "MenuLabels.hpp"
#include "Widgets.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

namespace hksr::framework::ui {
namespace {
constexpr float kDegToRad = 0.01745329252f;

std::string FormationDisplayName(const FollowFormation& f, Language language) {
    if (f.id == "column")
        return Translate(UiText::FormationPresetColumn, language);
    if (f.id == "row")
        return Translate(UiText::FormationPresetRow, language);
    if (f.id == "triangle")
        return Translate(UiText::FormationPresetTriangle, language);
    if (f.id == "escort")
        return Translate(UiText::FormationPresetEscort, language);
    return f.name;
}

std::string MakeUniqueFormationId(const FollowFormationLibrary& library) {
    std::set<std::string> used;
    for (const auto& f : library.formations)
        used.insert(f.id);
    for (int i = 1; i < 10000; ++i) {
        const std::string candidate = "custom-" + std::to_string(i);
        if (!used.count(candidate))
            return candidate;
    }
    return "custom-formation";
}

float SnapMeters(float value, bool snap) {
    if (!snap)
        return std::round(value * 20.f) / 20.f;
    return std::round(value * 5.f) / 5.f;
}
} // namespace

void Menu::Formations(ApplicationService& host, const ApplicationSnapshot& snapshot) {
    if (formation_dragging_slot_ < 0 &&
        (formations_revision_ != snapshot.follow_formations_revision || formation_draft_.formations.empty())) {
        formation_draft_ = snapshot.follow_formations;
        formations_revision_ = snapshot.follow_formations_revision;
    }

    ImGui::SetNextWindowPos({20, 20}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({740, 540}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(L(UiText::Formations), &formations_open_)) {
        ImGui::End();
        return;
    }

    bool changed = false;
    const bool disabled = !snapshot.prepared || snapshot.closing;
    ImGui::BeginDisabled(disabled);

    // Left column: formation list (Free + built-in presets + player custom formations).
    ImGui::BeginChild("##formation-list", {200, 0}, true);
    {
        const bool free_selected = formation_draft_.active_formation_id.empty();
        if (ImGui::Selectable(L(UiText::FormationFree), free_selected)) {
            formation_draft_.active_formation_id.clear();
            formation_dragging_slot_ = -1;
            changed = true;
        }
        ImGui::Separator();
        for (const auto& f : formation_draft_.formations) {
            const bool selected = f.id == formation_draft_.active_formation_id;
            const std::string label = FormationDisplayName(f, language_) + "###fmt-" + f.id;
            if (ImGui::Selectable(label.c_str(), selected)) {
                formation_draft_.active_formation_id = f.id;
                formation_slot_selected_ = 0;
                formation_dragging_slot_ = -1;
                changed = true;
            }
        }
        ImGui::Separator();
        if (ImGui::Button(L(UiText::FormationNew), {-1, 0})) {
            FollowFormation created;
            created.id = MakeUniqueFormationId(formation_draft_);
            created.name = created.id;
            created.builtin = false;
            created.facing = FormationFacing::MatchHeading;
            created.rotate_on_idle_turn = false;
            created.slots = {{-1.2f, -1.4f, 0.f}, {1.2f, -1.4f, 0.f}};
            formation_draft_.active_formation_id = created.id;
            formation_draft_.formations.push_back(std::move(created));
            formation_slot_selected_ = 0;
            formation_name_id_.clear();
            changed = true;
        }
        const auto* current_ptr = FindFollowFormation(formation_draft_, formation_draft_.active_formation_id);
        ImGui::BeginDisabled(!current_ptr);
        if (ImGui::Button(L(UiText::FormationDuplicate), {-1, 0}) && current_ptr) {
            FollowFormation copy = *current_ptr;
            copy.id = MakeUniqueFormationId(formation_draft_);
            copy.name = FormationDisplayName(*current_ptr, language_) + " Copy";
            copy.builtin = false;
            formation_draft_.active_formation_id = copy.id;
            formation_draft_.formations.push_back(std::move(copy));
            formation_slot_selected_ = 0;
            formation_name_id_.clear();
            changed = true;
        }
        if (current_ptr && current_ptr->builtin) {
            if (ImGui::Button(L(UiText::FormationResetPreset), {-1, 0})) {
                if (const auto preset = FindBuiltinFollowFormation(current_ptr->id)) {
                    if (auto* target = FindFollowFormation(formation_draft_, current_ptr->id)) {
                        *target = *preset;
                        formation_slot_selected_ = 0;
                        changed = true;
                    }
                }
            }
        } else {
            ImGui::BeginDisabled(!current_ptr || current_ptr->builtin);
            if (ImGui::Button(L(UiText::FormationDelete), {-1, 0}) && current_ptr && !current_ptr->builtin) {
                const std::string doomed = current_ptr->id;
                formation_draft_.formations.erase(
                    std::remove_if(formation_draft_.formations.begin(), formation_draft_.formations.end(),
                                   [&](const FollowFormation& f) { return f.id == doomed; }),
                    formation_draft_.formations.end());
                formation_draft_.active_formation_id.clear();
                formation_slot_selected_ = 0;
                formation_dragging_slot_ = -1;
                changed = true;
            }
            ImGui::EndDisabled();
        }
        ImGui::EndDisabled();
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right column: formation properties + interactive 2D top-down slot canvas + selected slot inspector.
    ImGui::BeginChild("##formation-editor", {0, 0}, false);
    if (auto* editing = FindFollowFormation(formation_draft_, formation_draft_.active_formation_id)) {
        if (formation_name_id_ != editing->id) {
            formation_name_id_ = editing->id;
            std::snprintf(formation_name_buf_, sizeof(formation_name_buf_), "%s", editing->name.c_str());
        }
        if (editing->slots.empty())
            editing->slots.push_back({0.f, -1.6f, 0.f});
        if (formation_slot_selected_ < 0 || formation_slot_selected_ >= static_cast<int>(editing->slots.size()))
            formation_slot_selected_ = 0;

        // Collect live occupancy on the active scene so the canvas highlights active followers.
        std::map<int, std::string> live_occupants;
        const auto* rows = snapshot.catalog && snapshot.catalog->rows ? snapshot.catalog->rows.get() : nullptr;
        const auto* skins = snapshot.catalog && snapshot.catalog->skins ? snapshot.catalog->skins.get() : nullptr;
        for (const auto& c : snapshot.characters) {
            if (c.deleting || !c.enabled)
                continue;
            if (snapshot.scene && c.scene != snapshot.scene->key)
                continue;
            if (c.follow.formation_id == editing->id && c.follow.assigned_slot > 0)
                live_occupants[c.follow.assigned_slot - 1] = ActorName(c.package, rows, language_, c.skin_id, skins);
        }

        if (!editing->builtin) {
            ImGui::SetNextItemWidth(240.f);
            if (ImGui::InputText(L(UiText::FormationName), formation_name_buf_, sizeof(formation_name_buf_))) {
                std::string next_name = formation_name_buf_;
                if (!next_name.empty()) {
                    editing->name = std::move(next_name);
                    changed = true;
                }
            }
        } else {
            ImGui::TextUnformatted(FormationDisplayName(*editing, language_).c_str());
        }

        const UiText facing_labels[] = {UiText::FormationFacingMatch, UiText::FormationFacingLeader};
        int facing_idx = editing->facing == FormationFacing::MatchHeading ? 0 : 1;
        ImGui::SetNextItemWidth(220.f);
        if (BeginChoices(L(UiText::FormationFacing), T(facing_labels[facing_idx]))) {
            for (int i = 0; i < 2; ++i) {
                if (ImGui::Selectable(L(facing_labels[i]), facing_idx == i)) {
                    editing->facing = i == 0 ? FormationFacing::MatchHeading : FormationFacing::FaceTarget;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::Checkbox(L(UiText::FormationRotateOnIdleTurn), &editing->rotate_on_idle_turn))
            changed = true;

        ImGui::Separator();
        Text(T(UiText::FormationCanvasHelp));
        ImGui::Checkbox(L(UiText::FormationSnapGrid), &formation_snap_grid_);

        // 2D Top-Down Interactive Canvas: +X right, +Z up (leader forward).
        constexpr float kCanvasPixels = 260.f;
        constexpr float kWorldHalfExtent = 5.5f;
        const ImVec2 canvas_pos = ImGui::GetCursorScreenPos();
        const ImVec2 canvas_size{kCanvasPixels, kCanvasPixels};
        const ImVec2 center{canvas_pos.x + canvas_size.x * 0.5f, canvas_pos.y + canvas_size.y * 0.5f};
        const float px_per_meter = (canvas_size.x * 0.5f) / kWorldHalfExtent;

        auto world_to_screen = [&](float x, float z) {
            return ImVec2{center.x + x * px_per_meter, center.y - z * px_per_meter};
        };

        ImGui::InvisibleButton("##formation-canvas", canvas_size);
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        const ImVec2 mouse = ImGui::GetIO().MousePos;

        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            int best = -1;
            float best_d2 = 22.f * 22.f;
            for (int i = 0; i < static_cast<int>(editing->slots.size()); ++i) {
                const auto& s = editing->slots[static_cast<std::size_t>(i)];
                const ImVec2 p = world_to_screen(s.lateral_x, s.longitudinal_z);
                const float dx = mouse.x - p.x;
                const float dy = mouse.y - p.y;
                const float d2 = dx * dx + dy * dy;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best = i;
                }
            }
            if (best >= 0) {
                formation_slot_selected_ = best;
                formation_dragging_slot_ = best;
            }
        }
        if (formation_dragging_slot_ >= 0) {
            if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
                formation_dragging_slot_ < static_cast<int>(editing->slots.size())) {
                float raw_x = std::clamp((mouse.x - center.x) / px_per_meter, -kWorldHalfExtent, kWorldHalfExtent);
                float raw_z = std::clamp((center.y - mouse.y) / px_per_meter, -kWorldHalfExtent, kWorldHalfExtent);
                raw_x = SnapMeters(raw_x, formation_snap_grid_);
                raw_z = SnapMeters(raw_z, formation_snap_grid_);
                auto& s = editing->slots[static_cast<std::size_t>(formation_dragging_slot_)];
                if (s.lateral_x != raw_x || s.longitudinal_z != raw_z) {
                    s.lateral_x = raw_x;
                    s.longitudinal_z = raw_z;
                    changed = true;
                }
            } else {
                formation_dragging_slot_ = -1;
            }
        }

        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 canvas_end{canvas_pos.x + canvas_size.x, canvas_pos.y + canvas_size.y};
        draw->AddRectFilled(canvas_pos, canvas_end, IM_COL32(22, 26, 34, 255), 4.f);
        draw->AddRect(canvas_pos, canvas_end, IM_COL32(76, 86, 106, 255), 4.f);
        draw->PushClipRect(canvas_pos, canvas_end, true);

        // 1 m gridlines
        for (int m = -5; m <= 5; ++m) {
            const ImU32 col = (m == 0) ? IM_COL32(90, 102, 124, 180) : IM_COL32(48, 54, 68, 130);
            const ImVec2 vx0 = world_to_screen(static_cast<float>(m), -kWorldHalfExtent);
            const ImVec2 vx1 = world_to_screen(static_cast<float>(m), kWorldHalfExtent);
            draw->AddLine(vx0, vx1, col);
            const ImVec2 hz0 = world_to_screen(-kWorldHalfExtent, static_cast<float>(m));
            const ImVec2 hz1 = world_to_screen(kWorldHalfExtent, static_cast<float>(m));
            draw->AddLine(hz0, hz1, col);
        }
        // Reference rings (1m, 2m, 4m)
        for (float r : {1.f, 2.f, 4.f})
            draw->AddCircle(center, r * px_per_meter, IM_COL32(72, 86, 110, 120), 48);

        // Leader forward triangle at center
        draw->AddTriangleFilled({center.x, center.y - 11.f}, {center.x - 8.f, center.y + 7.f},
                                {center.x + 8.f, center.y + 7.f}, IM_COL32(235, 198, 92, 255));
        draw->AddText({center.x + 5.f, canvas_pos.y + 4.f}, IM_COL32(180, 196, 220, 220), "+Z");
        draw->AddText({canvas_end.x - 24.f, center.y - 16.f}, IM_COL32(180, 196, 220, 220), "+X");

        // Slots
        for (int i = 0; i < static_cast<int>(editing->slots.size()); ++i) {
            const auto& s = editing->slots[static_cast<std::size_t>(i)];
            const ImVec2 p = world_to_screen(s.lateral_x, s.longitudinal_z);
            const bool is_selected = (i == formation_slot_selected_);
            const bool occupied = live_occupants.count(i) != 0;

            // Facing arrow
            float arrow_dx = 0.f;
            float arrow_dz = 1.f;
            if (editing->facing == FormationFacing::MatchHeading) {
                const float rad = s.yaw_offset_degrees * kDegToRad;
                arrow_dx = std::sin(rad);
                arrow_dz = std::cos(rad);
            } else {
                const float lx = -s.lateral_x;
                const float lz = -s.longitudinal_z;
                const float len = std::sqrt(lx * lx + lz * lz);
                if (len > 1e-3f) {
                    arrow_dx = lx / len;
                    arrow_dz = lz / len;
                }
            }
            const ImVec2 tip{p.x + arrow_dx * 19.f, p.y - arrow_dz * 19.f};
            draw->AddLine(p, tip, is_selected ? IM_COL32(255, 225, 120, 255) : IM_COL32(160, 210, 255, 210), 2.f);

            const ImU32 fill = is_selected ? IM_COL32(72, 168, 255, 255)
                               : occupied  ? IM_COL32(68, 196, 132, 235)
                                           : IM_COL32(84, 114, 158, 220);
            const ImU32 rim = is_selected ? IM_COL32(255, 255, 255, 255) : IM_COL32(20, 24, 30, 255);
            draw->AddCircleFilled(p, 11.f, fill, 24);
            draw->AddCircle(p, 11.f, rim, 24, is_selected ? 2.f : 1.f);

            char num_buf[16];
            std::snprintf(num_buf, sizeof(num_buf), "%d", i + 1);
            const ImVec2 txt_sz = ImGui::CalcTextSize(num_buf);
            draw->AddText({p.x - txt_sz.x * 0.5f, p.y - txt_sz.y * 0.5f}, IM_COL32(14, 18, 24, 255), num_buf);
        }
        draw->PopClipRect();

        // Slot list & buttons beside canvas
        ImGui::SameLine();
        ImGui::BeginGroup();
        if (ImGui::Button(L(UiText::FormationAddSlot), {150.f, 0}) && editing->slots.size() < 32) {
            const auto next = ResolveFormationSlot(*editing, editing->slots.size());
            editing->slots.push_back(next);
            formation_slot_selected_ = static_cast<int>(editing->slots.size()) - 1;
            changed = true;
        }
        if (ImGui::Button(L(UiText::FormationAddMirroredSlot), {150.f, 0}) && editing->slots.size() < 32) {
            const auto& src = editing->slots[static_cast<std::size_t>(formation_slot_selected_)];
            editing->slots.push_back(FormationSlot{-src.lateral_x, src.longitudinal_z, -src.yaw_offset_degrees});
            formation_slot_selected_ = static_cast<int>(editing->slots.size()) - 1;
            changed = true;
        }
        ImGui::BeginDisabled(editing->slots.size() <= 1);
        if (ImGui::Button(L(UiText::FormationRemoveSlot), {150.f, 0})) {
            editing->slots.erase(editing->slots.begin() + formation_slot_selected_);
            formation_slot_selected_ =
                std::clamp(formation_slot_selected_, 0, static_cast<int>(editing->slots.size()) - 1);
            changed = true;
        }
        ImGui::EndDisabled();
        ImGui::BeginDisabled(formation_slot_selected_ <= 0);
        if (ImGui::Button(L(UiText::FormationMoveSlotUp), {150.f, 0})) {
            std::swap(editing->slots[static_cast<std::size_t>(formation_slot_selected_)],
                      editing->slots[static_cast<std::size_t>(formation_slot_selected_ - 1)]);
            --formation_slot_selected_;
            changed = true;
        }
        ImGui::EndDisabled();
        ImGui::BeginDisabled(formation_slot_selected_ + 1 >= static_cast<int>(editing->slots.size()));
        if (ImGui::Button(L(UiText::FormationMoveSlotDown), {150.f, 0})) {
            std::swap(editing->slots[static_cast<std::size_t>(formation_slot_selected_)],
                      editing->slots[static_cast<std::size_t>(formation_slot_selected_ + 1)]);
            ++formation_slot_selected_;
            changed = true;
        }
        ImGui::EndDisabled();

        ImGui::Spacing();
        if (ImGui::BeginListBox("##formation-slots", {180.f, 130.f})) {
            const float row_width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
            for (int i = 0; i < static_cast<int>(editing->slots.size()); ++i) {
                const auto& s = editing->slots[static_cast<std::size_t>(i)];
                char row_buf[128];
                const auto occ = live_occupants.find(i);
                if (occ != live_occupants.end()) {
                    std::snprintf(row_buf, sizeof(row_buf), "#%d (%.1f, %.1f) %s###slot-%d", i + 1, s.lateral_x,
                                  s.longitudinal_z, occ->second.c_str(), i);
                } else {
                    std::snprintf(row_buf, sizeof(row_buf), "#%d (%.1f, %.1f)###slot-%d", i + 1, s.lateral_x,
                                  s.longitudinal_z, i);
                }
                if (ImGui::Selectable(row_buf, i == formation_slot_selected_, 0, {row_width, 0}))
                    formation_slot_selected_ = i;
                if (ImGui::IsItemHovered() && occ != live_occupants.end()) {
                    BeginHelp();
                    Text(occ->second);
                    EndHelp();
                }
            }
            ImGui::EndListBox();
        }
        ImGui::EndGroup();

        // Exact numeric controls for selected slot
        ImGui::Separator();
        auto& slot = editing->slots[static_cast<std::size_t>(formation_slot_selected_)];
        ImGui::Text("#%d", formation_slot_selected_ + 1);
        ImGui::SetNextItemWidth(220.f);
        if (ImGui::SliderFloat(L(UiText::FormationSlotX), &slot.lateral_x, -8.f, 8.f, "%.2f m"))
            changed = true;
        ImGui::SetNextItemWidth(220.f);
        if (ImGui::SliderFloat(L(UiText::FormationSlotZ), &slot.longitudinal_z, -8.f, 8.f, "%.2f m"))
            changed = true;
        if (editing->facing == FormationFacing::MatchHeading) {
            ImGui::SetNextItemWidth(220.f);
            if (ImGui::SliderFloat(L(UiText::FormationSlotYaw), &slot.yaw_offset_degrees, -180.f, 180.f, "%.0f deg"))
                changed = true;
        }
    } else {
        Text(T(UiText::FormationFreeHint));
    }
    ImGui::EndChild();

    ImGui::EndDisabled();

    if (changed) {
        Post(host, SetFollowFormations{formation_draft_});
    }

    ImGui::End();
}
} // namespace hksr::framework::ui
