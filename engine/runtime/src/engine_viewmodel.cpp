#include "gsr/runtime/engine.hpp"

#include "engine_internal.hpp"

#include <algorithm>
#include <cmath>

// First-person weapon model: loading, animation and the sounds stored in its sequences.

namespace gsr::runtime {

using namespace engine_detail;

bool Engine::should_mirror_viewmodel_x() const noexcept {
    const bool want_right = console_.get_bool("cl_righthand", true);
    // Original CS 1.6 v_*.mdl viewmodels are authored left-handed and mirrored when cl_righthand=1;
    // Half-Life 1 v_*.mdl viewmodels are authored right-handed and mirrored when cl_righthand=0.
    if (mod_manifest_.kind == formats::ModKind::CounterStrike) {
        return want_right;
    }
    return !want_right;
}

void Engine::upload_active_viewmodel() {
    if (!initialized_ || !device_) {
        return;
    }
    const bool use_mod = mod_arsenal_.is_active() && mod_arsenal_.active_def() != nullptr;
    const world::WeaponId active = weapons_.active_weapon();
    const std::string desired_vm_path = use_mod
        ? mod_arsenal_.active_def()->viewmodel_path
        : ((active == world::WeaponId::Satchel && weapons_.satchel_radio_out())
               ? std::string("models/v_satchel_radio.mdl")
               : std::string(world::weapon_spec(active).viewmodel_path));
    const bool want_righthand = console_.get_bool("cl_righthand", true);
    {
        std::scoped_lock lock(asset_mutex_);
        if (want_righthand == uploaded_vm_righthand_) {
            if (!use_mod && active == uploaded_vm_weapon_ && uploaded_vm_path_ == desired_vm_path) {
                return;
            }
            if (use_mod && uploaded_vm_path_ == desired_vm_path && !desired_vm_path.empty()) {
                return;
            }
        }
        uploaded_vm_weapon_ = active;
        uploaded_vm_path_ = desired_vm_path;
        uploaded_vm_righthand_ = want_righthand;
    }
    active_vm_is_mdl_ = false;
    active_vm_mdl_ = {};
    vm_animator_.reset();
    vm_last_event_seq_ = -1;
    vm_last_event_frame_ = -1;

    // Try authentic mod or /valve/ models/v_*.mdl (+ optional *t.mdl) first
    const std::string key = normalize_rel_key(desired_vm_path);
    if (auto mdl_bytes = read_registered_asset(key); mdl_bytes) {
        std::vector<u8> tex_mdl_bytes;
        if (key.size() > 4) {
            const std::string t_key = key.substr(0, key.size() - 4) + "t.mdl";
            if (auto tb = read_registered_asset(t_key); tb) {
                tex_mdl_bytes = std::move(*tb);
            }
        }
        if (auto parsed = formats::parse_mdl10(mdl_bytes.value(), tex_mdl_bytes);
            parsed && !parsed.value().indices.empty()) {
            active_vm_mdl_ = std::move(parsed).value();
            if (console_.get_bool("r_hd_textures", true)) {
                (void)apply_hd_mdl_texture_overrides(vfs_, key, active_vm_mdl_);
            }
            active_vm_is_mdl_ = true;

            const bool mirror_x = should_mirror_viewmodel_x();
            active_vm_rot_mode_ = std::clamp(static_cast<int>(console_.get_float("vm_rot_mode", 1.0f)), 0, 5);
            auto xf_vm = [&](const formats::MdlVertex& v) -> rhi::WorldVertexData {
                f32 px = v.pos[0], py = v.pos[1], pz = v.pos[2];
                f32 nx = v.normal[0], ny = v.normal[1], nz = v.normal[2];
                if (active_vm_rot_mode_ == 1) {
                    px = v.pos[2]; pz = -v.pos[0]; nx = v.normal[2]; nz = -v.normal[0];
                } else if (active_vm_rot_mode_ == 2) {
                    px = -v.pos[2]; pz = v.pos[0]; nx = -v.normal[2]; nz = v.normal[0];
                } else if (active_vm_rot_mode_ == 3) {
                    px = -v.pos[0]; pz = -v.pos[2]; nx = -v.normal[0]; nz = -v.normal[2];
                } else if (active_vm_rot_mode_ == 4) {
                    py = -v.pos[2]; pz = v.pos[1]; ny = -v.normal[2]; nz = v.normal[1];
                } else if (active_vm_rot_mode_ == 5) {
                    py = v.pos[2]; pz = -v.pos[1]; ny = v.normal[2]; nz = -v.normal[1];
                }
                if (mirror_x) {
                    px = -px;
                    nx = -nx;
                }
                return rhi::WorldVertexData{{px, py, pz}, {nx, ny, nz}, {v.uv[0], v.uv[1]}, {0.0f, 0.0f}, 5.0f};
            };

            scratch_vm_gpu_.clear();
            scratch_vm_gpu_.reserve(active_vm_mdl_.vertices.size());
            for (const auto& v : active_vm_mdl_.vertices) {
                scratch_vm_gpu_.push_back(xf_vm(v));
            }

            std::vector<u32> vm_indices = active_vm_mdl_.indices;
            if (mirror_x) {
                for (std::size_t i = 0; i + 2 < vm_indices.size(); i += 3) {
                    std::swap(vm_indices[i + 1], vm_indices[i + 2]);
                }
            }

            std::vector<rhi::WorldBatchData> batches;
            batches.reserve(active_vm_mdl_.batches.size());
            for (const auto& b : active_vm_mdl_.batches) {
                const bool masked = (b.texture_index < active_vm_mdl_.textures.size()) &&
                                    active_vm_mdl_.textures[b.texture_index].alpha_masked;
                batches.push_back(rhi::WorldBatchData{b.texture_index, b.first_index, b.index_count, false, 0u, 1.0f, {}, masked});
            }

            rhi::ViewmodelUploadData up{};
            up.vertices = scratch_vm_gpu_;
            up.indices = vm_indices;
            up.batches = batches;
            up.textures.reserve(active_vm_mdl_.textures.size());
            for (const auto& t : active_vm_mdl_.textures) {
                up.textures.push_back(rhi::WorldTextureData{t.width, t.height, t.rgba8});
            }
            (void)device_->upload_viewmodel(up);
            core::log_info("Viewmodel", "Uploaded GoldSrc MDL v10 viewmodel: " + key);
            return;
        }
    }

    // Fallback: clean-room procedural 3D weapon mesh oriented down Vulkan -Z
    const auto proc = world::build_procedural_viewmodel(active);
    scratch_vm_gpu_.clear();
    scratch_vm_gpu_.reserve(proc.vertices.size());
    const bool proc_mirror = !want_righthand;
    for (const auto& v : proc.vertices) {
        scratch_vm_gpu_.push_back(rhi::WorldVertexData{
            {proc_mirror ? -v.pos[0] : v.pos[0], v.pos[1], v.pos[2]},
            {proc_mirror ? -v.normal[0] : v.normal[0], v.normal[1], v.normal[2]},
            {v.uv[0], v.uv[1]},
            {v.lm_uv[0], v.lm_uv[1]},
            v.flags
        });
    }
    std::vector<u32> proc_indices = proc.indices;
    if (proc_mirror) {
        for (std::size_t i = 0; i + 2 < proc_indices.size(); i += 3) {
            std::swap(proc_indices[i + 1], proc_indices[i + 2]);
        }
    }
    std::array<rhi::WorldBatchData, 1> batch{{{0u, 0u, static_cast<u32>(proc_indices.size()), false}}};
    rhi::ViewmodelUploadData up{};
    up.vertices = scratch_vm_gpu_;
    up.indices = proc_indices;
    up.batches = batch;
    up.textures.push_back(rhi::WorldTextureData{proc.texture.width, proc.texture.height, proc.texture.rgba8});
    (void)device_->upload_viewmodel(up);
}

world::ViewmodelAnimInput Engine::viewmodel_anim_input() const noexcept {
    world::ViewmodelAnimInput in{};
    in.melee_hit = vm_melee_hit_;
    if (const auto* def = mod_arsenal_.is_active() ? mod_arsenal_.active_def() : nullptr; def != nullptr) {
        const auto* slot = mod_arsenal_.active_slot_state();
        in.classname = def->classname;
        in.state = mod_arsenal_.anim_state();
        in.serial = mod_arsenal_.anim_serial();
        in.attack_serial = mod_arsenal_.attack_serial();
        in.time_s = mod_arsenal_.anim_time();
        in.uses_clip = !def->melee && !def->is_grenade && !def->is_c4 && def->clip_size > 0;
        in.clip = (slot != nullptr) ? slot->clip : 0;
        in.silenced = mod_arsenal_.is_silenced();
        return in;
    }
    const auto& spec = weapons_.active_spec();
    in.classname = spec.classname;
    in.state = weapons_.anim_state();
    in.serial = weapons_.anim_serial();
    in.attack_serial = weapons_.attack_serial();
    in.time_s = weapons_.anim_time();
    in.uses_clip = spec.clip_size > 0;
    in.clip = weapons_.slot(weapons_.active_weapon()).clip;
    return in;
}

bool Engine::viewmodel_plays_action_sound() const noexcept {
    if (!active_vm_is_mdl_) return false;
    const world::ViewmodelAnimInput in = viewmodel_anim_input();
    switch (in.state) {
        case world::ModAnimState::Reload:
        case world::ModAnimState::ReloadStart:
        case world::ModAnimState::ReloadInsert:
        case world::ModAnimState::ReloadFinish:
        case world::ModAnimState::AddSilencer:
        case world::ModAnimState::DetachSilencer:
        case world::ModAnimState::PinPull:
            return world::viewmodel_action_has_sound(active_vm_mdl_, in);
        default:
            return false;
    }
}

void Engine::play_viewmodel_event_sounds(const formats::MdlSequence& sq, i32 after_frame, i32 through_frame) {
    for (const auto& ev : sq.events) {
        if (ev.event == 5004 && !ev.options.empty() && ev.frame > after_frame && ev.frame <= through_frame) {
            play_sound_auto({ev.options, {}, false, 0.72f, 1.0f});
        }
    }
}

u32 Engine::play_weapon_sound(audio::PlayDesc desc) {
    const std::string variant = world::pick_weapon_sound_variant(desc.clip_name, weapon_sound_roll_++);
    if (variant != desc.clip_name && ensure_sound_loaded(variant)) {
        desc.clip_name = variant;
    }
    return play_sound_auto(desc);
}

void Engine::update_viewmodel_animation() {
    if (!initialized_ || !device_ || !active_vm_is_mdl_ || active_vm_mdl_.sequences.empty()) {
        return;
    }

    const world::ViewmodelAnimInput anim_in = viewmodel_anim_input();
    const world::ViewmodelAnimFrame anim = vm_animator_.update(active_vm_mdl_, anim_in);
    const u32 seq_idx = anim.sequence;
    const f32 vm_t = anim.time_s;

    if (seq_idx < active_vm_mdl_.sequences.size()) {
        // Play the sounds stored in the sequence (mstudioevent_t 5004) as frames cross them
        const auto& sq = active_vm_mdl_.sequences[seq_idx];
        const i32 cur_frame = static_cast<i32>(std::floor(vm_t * std::max(1.0f, sq.fps)));
        if (anim.restarted || static_cast<i32>(seq_idx) != vm_last_event_seq_ || cur_frame < vm_last_event_frame_) {
            // A quick throw cuts the pin animation short; the pin is still heard
            if (anim_in.state == world::ModAnimState::Throw && vm_last_event_seq_ >= 0 &&
                static_cast<std::size_t>(vm_last_event_seq_) < active_vm_mdl_.sequences.size()) {
                const auto& pin = active_vm_mdl_.sequences[static_cast<std::size_t>(vm_last_event_seq_)];
                play_viewmodel_event_sounds(pin, vm_last_event_frame_, static_cast<i32>(pin.num_frames));
            }
            vm_last_event_seq_ = static_cast<i32>(seq_idx);
            vm_last_event_frame_ = -1;
        }
        play_viewmodel_event_sounds(sq, vm_last_event_frame_, cur_frame);
        vm_last_event_frame_ = cur_frame;
    }
    const bool mirror_x = should_mirror_viewmodel_x();
    active_vm_rot_mode_ = std::clamp(static_cast<int>(console_.get_float("vm_rot_mode", 1.0f)), 0, 5);
    const i32 qframe = static_cast<i32>(std::lround(std::max(0.0f, vm_t) * 60.0f));
    if (seq_idx == vm_cached_seq_ && qframe == vm_cached_qframe_ &&
        mirror_x == vm_cached_mirror_ && active_vm_rot_mode_ == vm_cached_rot_mode_) {
        return;
    }
    vm_cached_seq_ = seq_idx;
    vm_cached_qframe_ = qframe;
    vm_cached_mirror_ = mirror_x;
    vm_cached_rot_mode_ = active_vm_rot_mode_;
    formats::evaluate_mdl10_pose(active_vm_mdl_, seq_idx, vm_t, scratch_vm_pose_);
    formats::apply_mdl10_viewer_chrome_uvs(
        active_vm_mdl_,
        {0.0f, 0.0f, 1.0f},
        {0.0f, 1.0f, 0.0f},
        scratch_vm_pose_
    );
    scratch_vm_gpu_.resize(scratch_vm_pose_.size());
    for (std::size_t i = 0; i < scratch_vm_pose_.size(); ++i) {
        const auto& v = scratch_vm_pose_[i];
        f32 px = v.pos[0], py = v.pos[1], pz = v.pos[2];
        f32 nx = v.normal[0], ny = v.normal[1], nz = v.normal[2];
        if (active_vm_rot_mode_ == 1) {
            px = v.pos[2]; pz = -v.pos[0]; nx = v.normal[2]; nz = -v.normal[0];
        } else if (active_vm_rot_mode_ == 2) {
            px = -v.pos[2]; pz = v.pos[0]; nx = -v.normal[2]; nz = v.normal[0];
        } else if (active_vm_rot_mode_ == 3) {
            px = -v.pos[0]; pz = -v.pos[2]; nx = -v.normal[0]; nz = -v.normal[2];
        } else if (active_vm_rot_mode_ == 4) {
            py = -v.pos[2]; pz = v.pos[1]; ny = -v.normal[2]; nz = v.normal[1];
        } else if (active_vm_rot_mode_ == 5) {
            py = v.pos[2]; pz = -v.pos[1]; ny = v.normal[2]; nz = -v.normal[1];
        }
        if (mirror_x) {
            px = -px;
            nx = -nx;
        }
        scratch_vm_gpu_[i] = rhi::WorldVertexData{{px, py, pz}, {nx, ny, nz}, {v.uv[0], v.uv[1]}, {0.0f, 0.0f}, 5.0f};
    }
    device_->update_viewmodel_vertices(scratch_vm_gpu_);
}

} // namespace gsr::runtime
