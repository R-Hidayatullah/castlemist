// Included by gw2bgfx_view.cpp to share its archive loader and GPU draw list.
namespace {
void placeActor(float* world, float x, float y, float z, float facing, float scale = 1) {
    // All playable rigs and their riding sockets are -Z up, -Y forward.
    float rotate[16];
    bx::mtxRotateY(rotate, detail::CharacterMotion::pi-facing);
    bx::mtxMul(world, g.base, rotate);
    for (int i=0; i<12; ++i) world[i] *= scale;
    world[12] = x;
    world[13] = y;
    world[14] = z;
}

void poseActor(SceneActor& actor, int index, float dt) {
    auto& part = actor.part;
    auto* clip = index >= 0 ? &actor.clips[index] : nullptr;
    if (index != part.ownClip) {
        actor.blend.start();
        part.ownClip = index;
        part.clipTime = 0;
        if (clip) part.tracks = granny::trackIndexByName(*clip);
        part.effects.restart();
    }
    if (clip) part.clipTime = mdl::clip_time(part.clipTime+dt,clip->duration);
    actor.blend.remaining = std::max(0.f,actor.blend.remaining-dt/.14f);
    granny::composePose(part.bones,clip,part.clipTime,part.pose,&part.tracks,nullptr,&actor.blend);
    part.effects.frame.update(clip,part.clipTime);
}

// Estimate where the left foot is planted in a loop. The first harmonic
// of the foot height difference is insensitive to pelvis bobbing and lets
// a backward walk start half a cycle away from a forward walk on some rigs.
float strideOrigin(int index, const std::unordered_map<std::string,int>& tracks) {
    auto [it,added] = g.movement->strideOrigins.try_emplace(index,0.f);
    if (!added) return it->second;
    const int left = detail::find_bone(g.poseBones,"actionpoint:LeftFoot");
    const int right = detail::find_bone(g.poseBones,"actionpoint:RightFoot");
    if (left < 0 || right < 0) return 0;
    const auto& clip = g.clips[index];
    std::vector<granny::PoseXform> pose;
    constexpr float tau = 2*detail::CharacterMotion::pi;
    float c = 0, s = 0;
    for (int i=0; i<12; ++i) {
        const float phase = i/12.f;
        granny::composePose(g.poseBones,&clip,clip.duration*phase,pose,&tracks);
        const float height = pose[left].pos[2]-pose[right].pos[2];
        c += height*std::cos(tau*phase);
        s += height*std::sin(tau*phase);
    }
    if (std::hypot(c,s) > 1.f) it->second = std::atan2(s,c)/tau;
    return it->second;
}

void animatePlayer(float dt, bool removed) {
    auto& scene = *g.movement;
    const auto& p = scene.player;
    const auto [index,side] = p.clips(scene.names);
    const auto* secondary = side >= 0 ? &g.clips[side] : nullptr;
    if (index != current_animation() || scene.sideClip != side) {
        // Seat changes also move the origin. Never stand on a saddle.
        if (dt > 0 && !removed) scene.blend.start();
        else scene.blend.remaining = 0;
        if (index != current_animation()) set_animation(index);
        if (scene.sideClip != side) {
            scene.sideClip = side;
            scene.side = {};
            if (secondary) {
                scene.sideTracks = granny::trackIndexByName(*secondary);
                scene.side = {secondary,&scene.sideTracks,0,.5f};
            }
        }
    }
    const bool stride = p.groundStride(), stroke = p.stroke();
    const float duration = animation_duration(index);
    const float fade = p.dodgeLeft > 0 || p.airborne || p.landing > 0 ? .07f : .12f;
    scene.blend.remaining = std::max(0.f,scene.blend.remaining-dt/fade);
    if ((stride || stroke) && duration > 0) {
        if (!(stride && scene.striding) && !(stroke && scene.stroking)) scene.phase = 0;
        // Keep one normalized clock even when strafe and forward clips
        // have different durations. Measure the offsets once per rig/clip.
        float rate = 1/duration;
        if (secondary && secondary->duration > 0) rate = .5f*(rate+1/secondary->duration);
        scene.phase = mdl::clip_time(scene.phase+dt*rate*(stride ? p.strideRate() : 1.f),1.f);
        auto sampleTime = [&](int i, const auto& tracks) {
            const float offset = stride ? strideOrigin(i,tracks) : 0;
            return mdl::clip_time(scene.phase+offset,1.f)*animation_duration(i);
        };
        g.animTime = sampleTime(index,g.trackByName);
        if (secondary) scene.side.time = sampleTime(side,scene.sideTracks);
    } else if (p.dodgeLeft > 0) {
        g.animTime = duration*(1-p.dodgeLeft/p.dodgeDuration);
    } else if (p.airborne && p.vertical > 0 && !p.mounted) {
        // Finish takeoff once at the apex, even for short jump clips.
        g.animTime = duration*std::clamp(1-p.vertical/285.f,0.f,.999f);
    } else g.animTime += dt;
    scene.striding = stride;
    scene.stroking = stroke;
}

// Tilt around a point near the pelvis along the direction of travel. A
// backward stroke must tilt the opposite way to a forward stroke.
void tiltSwimmer(const detail::CharacterMotion& p) {
    const float angle = p.speed > .01f ? std::atan2(p.vx,p.vz) : p.facing;
    float align[16], pitch[16], back[16], tmp[16], rotation[16];
    bx::mtxRotateY(align,angle);
    bx::mtxRotateX(pitch,p.swimPitch);
    bx::mtxRotateY(back,-angle);
    bx::mtxMul(tmp,align,pitch);
    bx::mtxMul(rotation,tmp,back);
    const float pivot = p.height*.38f;
    g.world[12] = g.world[14] = 0;
    g.world[13] = -pivot;
    bx::mtxMul(tmp,g.world,rotation);
    std::copy_n(tmp,16,g.world);
    g.world[12] += p.x;
    g.world[13] += p.y+pivot;
    g.world[14] += p.z;
}

void updateActors(float dt) {
    auto& scene = *g.movement;
    auto& p = scene.player;
    bool removed = false;
    if (!p.mounted) removed |= scene.actors.erase(Companion::Mount) != 0;
    if (!p.seated) removed |= scene.actors.erase(Companion::Chair) != 0;
    if (removed) orderDraws();

    animatePlayer(dt,removed);
    placeActor(g.world,p.x,p.y,p.z,p.facing);
    if (p.submerged() && std::abs(p.swimPitch) > .001f) tiltSwimmer(p);

    for (auto& [type, ptr] : scene.actors) {
        auto& actor = *ptr;
        auto& part = actor.part;
        if (type == Companion::Mini) {
            float ground = detail::Meadow::height(p.miniX,p.miniZ);
            float y = std::max(ground, std::min(-8.f,p.y+.3f*p.height));
            int clip = ground < -8 ? actor.names.find("uwmswimf") : -1;
            if (clip < 0 && p.miniMoving) clip = actor.names.find("ugmrunf");
            if (clip < 0) clip = actor.names.find("ugmidle");
            if (clip < 0) clip = actor.names.find("ummidle");
            poseActor(actor,clip,dt);
            placeActor(part.world,p.miniX,y,p.miniZ,p.miniFacing,actor.scale);
            continue;
        }
        int clip = actor.names.find(p.seated ? "ugmidle" : p.locomotion());
        if (clip < 0) clip = actor.names.find("ummidle");
        poseActor(actor,clip,dt);
        placeActor(part.world,p.x,p.y,p.z,p.facing);
        // The action point is already animated in model space. Keep the
        // seated rig upright and follow the socket's three translation axes.
        const auto& seat = part.pose[actor.seat];
        auto anchor = bx::mul(bx::Vec3(seat.pos[0],seat.pos[1],seat.pos[2]),part.world);
        placeActor(g.world,anchor.x,anchor.y,anchor.z,p.facing);
        if (p.mounted && clip >= 0 && actor.clips[clip].duration > 0)
            g.animTime = part.clipTime * animation_duration(current_animation()) / actor.clips[clip].duration;
    }
}

void movementCamera(float* eye, float* at) {
    const auto& p = g.movement->player;
    float distance = (p.mounted ? 310.f : std::max(130.f,p.height*2.35f)) * p.zoom;
    at[0] = p.x;
    at[1] = p.y + (p.mounted ? 83.f : p.height*(p.swimming ? .45f : .53f));
    at[2] = p.z;
    const float dx = std::sin(p.yaw)*std::cos(p.pitch)*distance;
    const float dz = std::cos(p.yaw)*std::cos(p.pitch)*distance;
    float rise = distance*std::sin(p.pitch);
    // Raise the sight line over intervening ridges at long zoom distances.
    for (int i=1; i<=12; ++i) {
        float f = i/12.f;
        float floor = detail::Meadow::height(p.x-dx*f,p.z-dz*f);
        rise = std::max(rise,(floor+8-at[1])/f);
    }
    eye[0] = at[0]-dx;
    eye[1] = at[1]+rise;
    eye[2] = at[2]-dz;
}
} // namespace

bool movement_active() { return bool(g.movement); }

MovementStatus movement_status() {
    if (!g.movement) return {};
    return {g.movement->sideClip,int(g.movement->player.endurance)};
}

bool begin_movement(std::string& error) {
    error.clear();
    if (g.movement) return true;
    if (!has_model() || g.race < 0 || !has_skeleton()) {
        error = "Build a playable character first.";
        return false;
    }
    auto scene = std::make_unique<MovementScene>();
    for (int i=0; i<animation_count(); ++i) scene->names.add(animation_name(i),i);
    if (scene->names.find("ugmidle") < 0 || scene->names.find("ugmrunf") < 0) {
        error = "This rig does not have an idle and run animation bank.";
        return false;
    }
    if (!scene->meadow.build(g.preview,error)) {
        if (error.empty()) error = "Could not create the movement surface.";
        return false;
    }
    scene->previousClip = current_animation();
    scene->previousTime = anim_time();
    scene->previousPlaying = is_playing();
    set_playing(false);
    g.movement = std::move(scene);
    reset_movement();
    return true;
}

void end_movement() {
    if (!g.movement) return;
    set_animation(g.movement->previousClip);
    set_anim_time(g.movement->previousTime);
    set_playing(g.movement->previousPlaying);
    g.movement.reset();
    orderDraws();
    buildWorld();
}

void reset_movement() {
    if (!g.movement) return;
    auto& p = g.movement->player;
    p = {};
    g.movement->blend = {};
    g.animTime = 0;
    p.mounted = g.movement->actors.contains(Companion::Mount);
    int head = detail::find_bone(g.poseBones,"bone:Head");
    if (head >= 0) {
        granny::composePose(g.poseBones,nullptr,0,g.pose);
        p.height = std::clamp(std::abs(g.pose[head].pos[2])+7,42.f,120.f);
    }
    updateActors(0);
}

void move_character(MovementInput input, float seconds) {
    if (!g.movement || !(seconds > 0)) return;
    const float dt = std::min(seconds,.1f);
    g.movement->player.advance(input,dt);
    updateActors(dt);
}

bool movement_emote(int clip) {
    if (!g.movement || clip < -1 || clip >= animation_count()) return false;
    auto& scene = *g.movement;
    auto& p = scene.player;
    if (!p.canPose()) return false;
    if (p.seated && clip >= 0) {
        int chair = -1;
        for (auto action : {"laugh","wave","cheer","beckon","thanks","talk"}) {
            if (scene.names.find(std::string("uge")+action) == clip)
                chair = scene.names.find(std::string("chair")+action);
        }
        if (chair >= 0) clip = chair;
        else if (clip == scene.names.find("ugesit08")) clip = scene.names.find("chaira");
        else p.seated = false;
    } else p.seated = false;
    p.mounted = false;
    p.stop();
    p.emote = clip;
    g.animTime = 0;
    updateActors(0);
    return true;
}

uint32_t companion_file(Companion type) {
    if (!g.movement) return 0;
    auto it = g.movement->actors.find(type);
    return it != g.movement->actors.end() ? it->second->file : 0;
}

bool set_companion(Gw2Dat& dat, Companion type, uint32_t fileId, std::string& error) {
    error.clear();
    if (!g.movement) { error = "Open the movement preview first."; return false; }
    auto& scene = *g.movement;
    auto& player = scene.player;
    if (type != Companion::Mini && fileId && !player.canPose()) {
        error = "Return to land before riding or sitting.";
        return false;
    }
    if (fileId) {
        auto tpl = castlemist::tpl::get_or_auto_load();
        const auto base = get_by_base_id(dat,fileId);
        if (!tpl || !base || base > dat.mft_data_list.size()) {
            error = "Model file ID or packfile template unavailable.";
            return false;
        }
        auto actor = std::make_unique<SceneActor>();
        actor->file = fileId;
        auto& part = actor->part;
        part.independent = true;
        try {
            auto header = decomp(dat,base-1,12);
            if (header.size()<12 || std::memcmp(header.data()+8,"MODL",4)) {
                error = "Enter a model file ID from this archive.";
                return false;
            }
            auto bytes = decomp(dat,base-1);
            mdl::Extractor ex(bytes,*tpl);
            auto model = ex.extract();
            auto geosets = ex.extractGeosetsRaw();
            resolveRig(dat,*tpl,model,part.rig,part.bones);
            if (type != Companion::Mini) {
                actor->seat = detail::find_bone(part.bones,"actionpoint:MountA");
                if (actor->seat < 0) actor->seat = detail::find_bone(part.bones,"MountA");
                if (actor->seat < 0) {
                    error = "This model has no MountA seat.";
                    return false;
                }
            } else {
                float extent = 1;
                for (auto& mesh : geosets) if (!mesh.lodProxy)
                    for (int i=0; i<3; ++i) extent = std::max(extent,mesh.maxB[i]-mesh.minB[i]);
                actor->scale = std::min(1.f,38.f/extent);
            }
            part.visibility.rest = model.restVisibility();
            mdl::resolveAnimImports(model,*tpl,[&](uint32_t file) {
                auto b = get_by_base_id(dat,file);
                return b && b <= dat.mft_data_list.size() ? decomp(dat,b-1) : std::vector<uint8_t>{};
            });
            for (const auto& c : model.anim.clips) {
                auto clip = c.decode();
                if (!clip.valid) continue;
                actor->names.add(clip.name,int(actor->clips.size()));
                actor->clips.push_back(std::move(clip));
                part.visibility.clips.push_back(c.visibility);
            }
            if (type == Companion::Mount && (actor->names.find("ummrunf") < 0 ||
                scene.names.find("ummidle") < 0 || scene.names.find("ummrunf") < 0)) {
                error = "The mount or rider is missing riding clips.";
                return false;
            }
            if (type == Companion::Chair && scene.names.find("chaira") < 0) {
                error = "The character has no chair pose.";
                return false;
            }
            if (!buildDraws(dat,*tpl,model,geosets,part.rig,part,error)) return false;
            if (type == Companion::Mount)
                part.mount = extract::MountDyes{db::default_dyes(base,L"")};
        } catch (const std::exception& e) {
            error = std::string("Could not load scene model. ") + e.what();
            return false;
        }
        scene.actors[type] = std::move(actor);
    } else scene.actors.erase(type);
    if (type == Companion::Mount) {
        player.mounted = fileId != 0;
        if (fileId) player.seated = false;
    }
    if (type == Companion::Chair) {
        player.seated = fileId != 0;
        if (fileId) player.mounted = false;
    }
    if (type != Companion::Mini) {
        player.emote = -1;
        player.stop();
    }
    updateActors(0);
    orderDraws();
    return true;
}
