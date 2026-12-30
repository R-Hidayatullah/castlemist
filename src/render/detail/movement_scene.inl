// Included by gw2bgfx_view.cpp to share its archive loader and GPU draw list.
namespace {
// Use the same material selection, shader bytes, sampler states and engine
// constants as the equipped character. The two control maps belong to this
// generated heightfield, so a map's PIMG coordinates would be incorrect.
std::unique_ptr<Part> movementTerrain(Gw2Dat& dat) {
    using detail::Meadow;
    auto tpl = castlemist::tpl::get_or_auto_load();
    if (!tpl) return {};
    auto part = std::make_unique<Part>();
    part->independent = true;
    bx::mtxIdentity(part->world);
    mdl::Model model;
    auto& material = model.materials.emplace_back();
    material.materialFile = 184988;
    // Four diffuse / normal pairs from the first patch of map file 1513607.
    material.textures = {{194522},{290177},{291819},{191062},{},{},
                         {194524},{290179},{1513590},{191064}};
    constexpr int cells = Meadow::cells;
    constexpr float step = Meadow::step;
    static_assert((cells+1)*(cells+1) <= UINT16_MAX);
    struct Vertex { float p[3], n[3], t[3], b[3], control[2], detail[2]; };
    std::vector<mdl::GeosetRaw> meshes(1);
    auto& mesh = meshes.front();
    mesh.fvf = GR_FVF_POSITION | GR_FVF_NORMAL | GR_FVF_TANGENT | GR_FVF_BITANGENT | 0x300;
    mesh.vertexCount = (cells+1)*(cells+1);
    mesh.vertexBytes.resize(mesh.vertexCount*sizeof(Vertex));
    mesh.indices.reserve(cells*cells*6);
    for (int j=0; j<=cells; ++j) for (int i=0; i<=cells; ++i) {
        const float x = i*step-Meadow::edge, z = j*step-Meadow::edge;
        const auto n = bx::normalize(bx::Vec3(Meadow::vertex(x-step,z)-Meadow::vertex(x+step,z),
                                              2*step,Meadow::vertex(x,z-step)-Meadow::vertex(x,z+step)));
        const auto t = bx::normalize(bx::Vec3(n.y,-n.x,0));
        const auto b = bx::cross(t,n);
        const Vertex v{{x,Meadow::vertex(x,z),z},{n.x,n.y,n.z},{t.x,t.y,t.z},{b.x,b.y,b.z},
                       {float(i)/cells,float(j)/cells},{i*.125f,j*.125f}};
        const int k = j*(cells+1)+i;
        std::memcpy(mesh.vertexBytes.data()+k*sizeof(v),&v,sizeof(v));
        if (i<cells && j<cells)
            for (int index : {k,k+cells+1,k+1,k+1,k+cells+1,k+cells+2})
                mesh.indices.push_back(uint16_t(index));
    }
    constexpr int side = detail::MeadowScene::controlSize;
    std::vector<uint8_t> weights(side*side*4);
    for (int j=0; j<side; ++j) for (int i=0; i<side; ++i) {
        const float x = ((i+.5f)*2/side-1)*Meadow::edge, z = ((j+.5f)*2/side-1)*Meadow::edge;
        const float y = Meadow::height(x,z);
        const float trail = std::abs(x-48*std::sin(z*.008f));
        const float path = 1-Meadow::smooth((trail-28)/42);
        const float shore = 1-Meadow::smooth((y-3)/42);
        const float hill = Meadow::smooth((y-110)/96);
        // The terrain shader weights detail textures D,C,B,A by RGBA.
        auto w = weights.data()+4*(j*side+i);
        w[0] = uint8_t(255*path*(1-shore));
        w[1] = uint8_t(255*shore);
        w[2] = uint8_t(255*hill);
        w[3] = uint8_t(255*(1-std::max({hill,shore,path})));
    }
    constexpr uint32_t clamp = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
    part->atlas[0] = bgfx::createTexture2D(side,side,false,1,bgfx::TextureFormat::RGBA8,clamp,
                                          bgfx::copy(weights.data(),uint32_t(weights.size())));
    part->atlas[1] = bgfx::createTexture2D(side,side,false,1,bgfx::TextureFormat::RGBA8,clamp);
    if (!bgfx::isValid(part->atlas[0]) || !bgfx::isValid(part->atlas[1])) return {};
    std::vector<uint32_t> modx(side*side,detail::MeadowScene::neutral);
    bgfx::updateTexture2D(part->atlas[1],0,0,0,0,side,side,bgfx::copy(modx.data(),side*side*4));
    bgfx::TextureHandle controls[6];
    for (auto& h : controls) h = BGFX_INVALID_HANDLE;
    controls[4] = part->atlas[0];
    controls[5] = part->atlas[1];
    std::string reason;
    if (!buildDraws(dat,*tpl,model,meshes,part->rig,*part,reason,nullptr,nullptr,controls) ||
        part->missingTextures) {
        trace("Explore terrain unavailable: %s, %d missing textures\n",reason.c_str(),part->missingTextures);
        return {};
    }
    return part;
}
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

void poseActor(SceneActor& actor, int index, float dt, float progress = -1) {
    auto& part = actor.part;
    auto* clip = index >= 0 ? &actor.clips[index] : nullptr;
    if (index != part.ownClip) {
        actor.blend.start();
        part.ownClip = index;
        part.clipTime = 0;
        if (clip) part.tracks = granny::trackIndexByName(*clip);
        part.effects.restart();
    }
    if (clip) part.clipTime = progress >= 0 ? clip->duration*progress :
                              mdl::clip_time(part.clipTime+dt,clip->duration);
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
    auto& p = scene.player;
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
    if (p.skill) {
        g.animTime = duration*std::clamp(1-p.skillLeft/p.skillDuration,0.f,.999f);
    } else if ((stride || stroke) && duration > 0) {
        if (!(stride && scene.striding) && !(stroke && scene.stroking)) scene.phase = 0;
        // Keep one normalized clock even when strafe and forward clips
        // have different durations. Measure the offsets once per rig/clip.
        float rate = 1/duration;
        if (secondary && secondary->duration > 0) rate = .5f*(rate+1/secondary->duration);
        const float previous = scene.phase;
        scene.phase = mdl::clip_time(scene.phase+dt*rate*(stride ? p.strideRate() : 1.f),1.f);
        // Use the primary leg pose's actual clock, including the phase shift
        // used when blending strafes. Keep distance cadence for unmarked rigs.
        if (stride && dt > 0 && !g.clipContacts[index].phases.empty() &&
            (p.cue == MovementCue::Quiet || p.cue == MovementCue::Step)) {
            const float offset = strideOrigin(index,g.trackByName);
            const bool planted = g.clipContacts[index].crossed(mdl::clip_time(previous+offset,1.f),
                                                               mdl::clip_time(scene.phase+offset,1.f));
            p.cue = planted ? MovementCue::Step : MovementCue::Quiet;
        }
        auto sampleTime = [&](int i, const auto& tracks) {
            const float offset = stride ? strideOrigin(i,tracks) : 0;
            return mdl::clip_time(scene.phase+offset,1.f)*animation_duration(i);
        };
        g.animTime = sampleTime(index,g.trackByName);
        if (secondary) scene.side.time = sampleTime(side,scene.sideTracks);
    } else if (p.dodgeLeft > 0) {
        g.animTime = duration*(1-p.dodgeLeft/p.dodgeDuration);
    } else if (p.airborne && p.vertical > 0 && !p.mounted && !p.gliding) {
        // Finish takeoff once at the apex, even for short jump clips.
        g.animTime = duration*std::clamp(1-p.vertical/285.f,0.f,.999f);
    } else g.animTime += dt;
    scene.striding = stride;
    scene.stroking = stroke;
}

// Tilt around a point near the pelvis along the direction of travel. A
// backward stroke must tilt the opposite way to a forward stroke.
void tiltSwimmer(const detail::CharacterMotion& p, float* world) {
    const float angle = p.speed > .01f ? std::atan2(p.vx,p.vz) : p.facing;
    float align[16], pitch[16], back[16], tmp[16], rotation[16];
    bx::mtxRotateY(align,angle);
    bx::mtxRotateX(pitch,p.mounted ? std::clamp(p.swimPitch,-.55f,.55f) : p.swimPitch);
    bx::mtxRotateY(back,-angle);
    bx::mtxMul(tmp,align,pitch);
    bx::mtxMul(rotation,tmp,back);
    const float pivot = p.height*.38f;
    world[12] = world[14] = 0;
    world[13] = -pivot;
    bx::mtxMul(tmp,world,rotation);
    std::copy_n(tmp,16,world);
    world[12] += p.x;
    world[13] += p.y+pivot;
    world[14] += p.z;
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
    if (!p.mounted && p.submerged() && std::abs(p.swimPitch) > .001f) tiltSwimmer(p,g.world);

    for (auto& [type, ptr] : scene.actors) {
        auto& actor = *ptr;
        auto& part = actor.part;
        if (type == Companion::Prop) {
            poseActor(actor,actor.names.find("ugmidle"),dt);
            // Show the standalone preview alongside the character. Many
            // instruments and toys have an off-centre attachment origin.
            placeActor(part.world,p.x-53*std::cos(p.yaw),p.y+.45f*p.height,
                       p.z+53*std::sin(p.yaw),p.facing,actor.scale);
            for (int i=0; i<3; ++i) for (int j=0; j<3; ++j)
                part.world[12+i] -= part.world[4*j+i]*actor.centre[j];
            continue;
        }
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
        int clip = p.mounted ? p.mountClip(actor.names) : actor.names.find("chaira");
        if (clip < 0 && p.seated) clip = actor.names.find("ugmidle");
        const float progress = p.skill ? std::clamp(1-p.skillLeft/p.skillDuration,0.f,.999f) : -1.f;
        poseActor(actor,clip,dt,progress);
        placeActor(part.world,p.x,p.y,p.z,p.facing);
        if (p.mounted && std::abs(p.swimPitch) > .001f) tiltSwimmer(p,part.world);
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
    float distance = (p.flying() ? 560.f : p.riding(MountKind::Turtle) ? 425.f :
                      p.mounted ? 310.f : p.gliding ? p.height*3.9f : std::max(130.f,p.height*2.35f)) * p.zoom;
    if (p.submerged()) distance = std::min(distance,p.mounted ? 290.f : 160.f);
    at[0] = p.x;
    at[1] = p.y + (p.flying() ? 112.f : p.mounted ? 83.f : p.height*(p.swimming ? .45f : .53f));
    at[2] = p.z;
    const float dx = std::sin(p.yaw)*std::cos(p.pitch)*distance;
    const float dz = std::cos(p.yaw)*std::cos(p.pitch)*distance;
    float rise = distance*std::sin(p.pitch);
    if (p.submerged() && at[1] < -10) rise = std::min(rise,-8-at[1]);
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
    const auto& scene = *g.movement;
    const auto& p = scene.player;
    MovementStatus status;
    status.sideClip = scene.sideClip;
    status.endurance = int(p.endurance);
    status.gameTerrain = bool(scene.terrain);
    status.mount = p.mount;
    status.cue = p.cue;
    status.charge = int(100*p.charge);
    status.lift = int(p.lift);
    status.depth = p.swimming ? int(p.waterline()-p.y) : 0;
    status.gliding = p.gliding;
    status.airborne = p.airborne;
    if (auto it = scene.actors.find(Companion::Mount); it != scene.actors.end()) {
        const auto& actor = *it->second;
        if (actor.part.ownClip >= 0) status.mountClip = actor.clips[actor.part.ownClip].name;
    }
    return status;
}

bool begin_movement(Gw2Dat& dat, std::string& error) {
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
    if (!g.trace) openTrace();
    trace("Explore ground AMAT 184988\n");
    scene->terrain = movementTerrain(dat);
    if (!scene->meadow.build(g.preview,!scene->terrain,error)) {
        if (error.empty()) error = "Could not create the movement surface.";
        return false;
    }
    scene->previousMode = character_mode();
    set_character_mode(CharacterMode::Game);
    scene->previousClip = current_animation();
    scene->previousTime = anim_time();
    scene->previousPlaying = is_playing();
    set_playing(false);
    g.movement = std::move(scene);
    orderDraws();
    reset_movement();
    return true;
}

void end_movement() {
    if (!g.movement) return;
    set_animation(g.movement->previousClip);
    set_anim_time(g.movement->previousTime);
    set_playing(g.movement->previousPlaying);
    const auto mode = g.movement->previousMode;
    g.movement.reset();
    set_character_mode(mode);
    orderDraws();
    buildWorld();
}

void reset_movement() {
    if (!g.movement) return;
    auto& p = g.movement->player;
    p = {};
    for (auto [part,draw] : g.ordered)
        if (draw->cloth) draw->cloth->reset = true;
    g.movement->blend = {};
    g.animTime = 0;
    if (auto it = g.movement->actors.find(Companion::Mount); it != g.movement->actors.end())
        p.changeMount(true,it->second->kind);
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
    g.movement->clothTime = std::min(.1f,g.movement->clothTime+dt);
    g.movement->player.advance(input,dt);
    updateActors(dt);
}

// The decoded banks distinguish attacks (a) and casts (c) after
// the weapon and locale fields. Offer only the common weapon banks.
SkillKind skill_kind(int clip) {
    if (clip < 0 || clip >= animation_count()) return SkillKind::None;
    std::string_view name = animation_name(clip);
    if (name.size() <= 3) return SkillKind::None;
    auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c+32) : c; };
    const char locale = lower(name[1]), kind = lower(name[2]);
    if (lower(name[0]) != 'w' || (kind != 'a' && kind != 'c')) return SkillKind::None;
    if (locale == 'w') return SkillKind::Water;
    if (locale != 'g') return SkillKind::None;
    return kind == 'a' ? SkillKind::Attack : SkillKind::Cast;
}

bool movement_skill(int clip) {
    const auto kind = skill_kind(clip);
    if (!g.movement || kind == SkillKind::None || !(animation_duration(clip) > 0)) return false;
    auto& p = g.movement->player;
    if (p.mounted || p.airborne || p.dodgeLeft > 0 || p.swimming != (kind == SkillKind::Water))
        return false;
    p.seated = false;
    p.emote = -1;
    p.skill = 1;
    p.skillClip = clip;
    p.skillDuration = p.skillLeft = animation_duration(clip);
    updateActors(0);
    return true;
}

bool movement_emote(int clip) {
    if (!g.movement || clip < -1 || clip >= animation_count()) return false;
    auto& scene = *g.movement;
    auto& p = scene.player;
    if (clip < 0 && p.skill) {
        p.skill = 0;
        updateActors(0);
        return true;
    }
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
    p.changeMount(false);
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

bool set_companion(Gw2Dat& dat, Companion type, uint32_t fileId, std::string& error, uint32_t defaultSkin) {
    error.clear();
    if (!g.movement) { error = "Open the movement preview first."; return false; }
    auto& scene = *g.movement;
    auto& player = scene.player;
    const bool riding = type == Companion::Mount || type == Companion::Chair;
    if (riding && fileId && !player.canPose() && (type == Companion::Chair || player.dodgeLeft > 0)) {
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
            if (riding) {
                actor->seat = detail::find_bone(part.bones,"actionpoint:MountA");
                if (actor->seat < 0) actor->seat = detail::find_bone(part.bones,"MountA");
                if (actor->seat < 0) {
                    error = "This model has no MountA seat.";
                    return false;
                }
            } else if (type == Companion::Prop) {
                float lo[3]{FLT_MAX,FLT_MAX,FLT_MAX}, hi[3]{-FLT_MAX,-FLT_MAX,-FLT_MAX};
                for (const auto& mesh : geosets) if (!mesh.lodProxy)
                    for (int i=0; i<3; ++i) {
                        lo[i] = std::min(lo[i],mesh.minB[i]);
                        hi[i] = std::max(hi[i],mesh.maxB[i]);
                    }
                float extent = 1;
                for (int i=0; i<3; ++i) if (hi[i]>=lo[i]) {
                    actor->centre[i] = (lo[i]+hi[i])*.5f;
                    extent = std::max(extent,hi[i]-lo[i]);
                }
                actor->scale = std::min(2.f,66.f/extent);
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
            if (type == Companion::Mount) {
                actor->kind = detail::mountKind(defaultSkin,actor->names);
                if (player.swimming && actor->kind != MountKind::Skimmer && actor->kind != MountKind::Turtle) {
                    error = "Only Skimmer and Siege Turtle can be ridden in deep water.";
                    return false;
                }
                if (player.airborne && actor->kind != MountKind::Skyscale && actor->kind != MountKind::Griffon) {
                    error = "Only Skyscale and Griffon can be mounted in midair.";
                    return false;
                }
            }
            if (type == Companion::Mount && ((actor->names.find("ummrunf") < 0 &&
                actor->names.find("ummsprintf") < 0) ||
                scene.names.find("ummidle") < 0 || scene.names.find("ummrunf") < 0)) {
                error = "The mount or rider is missing riding clips.";
                return false;
            }
            if (type == Companion::Chair && scene.names.find("chaira") < 0) {
                error = "The character has no chair pose.";
                return false;
            }
            std::vector<size_t> clothPieces;
            if (type == Companion::Mount)
                clothPieces = detail::appendCloth(model,geosets,"COG",true);
            if (!buildDraws(dat,*tpl,model,geosets,part.rig,part,error,nullptr,nullptr,{},clothPieces)) return false;
            if (type == Companion::Mount)
                part.mount = extract::MountDyes{db::default_dyes(base,L"")};
        } catch (const std::exception& e) {
            error = std::string("Could not load scene model. ") + e.what();
            return false;
        }
        scene.actors[type] = std::move(actor);
    } else scene.actors.erase(type);
    if (type == Companion::Mount) {
        const float depth = player.waterline()-player.y;
        player.changeMount(fileId != 0,fileId ? scene.actors.at(type)->kind : MountKind::Generic);
        if (player.swimming)
            player.y = std::max(detail::Meadow::height(player.x,player.z),player.waterline()-depth);
    }
    if (type == Companion::Chair) {
        player.seated = fileId != 0;
        if (fileId) player.changeMount(false);
    }
    if (riding) {
        player.emote = -1;
        player.stop();
    }
    updateActors(0);
    orderDraws();
    return true;
}
