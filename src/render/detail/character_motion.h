#pragma once

#include "castlemist/render/gw2bgfx_view.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <string_view>
#include <unordered_map>

namespace castlemist::gw2bgfxview::detail {

// Animation banks use space-padded direction fields and mixed case.
struct MotionClips {
    std::unordered_map<std::string, int> names;
    void add(std::string_view name, int index) {
        std::string key;
        for (char c : name) {
            if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            if (c != ' ') key += c;
        }
        names.try_emplace(key, index);
    }
    int find(std::string_view key) const {
        auto it = names.find(std::string(key));
        return it == names.end() ? -1 : it->second;
    }
    int first(std::initializer_list<const char*> choices) const {
        for (auto key : choices) if (int index = find(key); index >= 0) return index;
        return -1;
    }
};

// Type 298 links a skin to the family's default type 302. A pasted MODL
// can bypass the catalog, so recognize the distinctive tracks as well.
inline MountKind mountKind(uint32_t skin, const MotionClips& bank) {
    using enum MountKind;
    switch (skin) {
    case 1: return Raptor;
    case 2: return Skimmer;
    case 3: return Springer;
    case 4: return Griffon;
    case 6: return Jackal;
    case 103: return Beetle;
    case 161: return Warclaw;
    case 186: return Skyscale;
    case 397: return Turtle;
    }
    if (bank.first({"ummhover","ummwall"}) >= 0) return Skyscale;
    if (bank.find("ummglidef") >= 0) return Griffon;
    if (bank.find("ummslam") >= 0) return Turtle;
    if (bank.find("ummslide") >= 0) return Beetle;
    if (bank.find("ummdash") >= 0) return Jackal;
    if (bank.find("ummevadef") >= 0) return Warclaw;
    if (bank.find("ummabilitya") >= 0) return Springer;
    if (bank.first({"umatwist","ummabilityr"}) >= 0) return Skimmer;
    if (bank.find("umaleap") >= 0) return Raptor;
    return Generic;
}

// The mesh and the controller share the same triangle diagonal, even at
// the shore. Positions here are in renderer coordinates (+Y up).
struct Meadow {
    static constexpr int cells = 160;
    static constexpr float step = 24, edge = cells * step / 2;
    static float smooth(float t) {
        t = std::clamp(t, 0.f, 1.f);
        return t*t*(3-2*t);
    }
    static float vertex(float x, float z) {
        const float shore = z + 95*std::sin(.004f*x) - .00032f*x*x;
        const float lake = smooth((shore-220)/660) * smooth((1790-shore)/470);
        const float hills = smooth((std::hypot(x,z)-140)/640);
        const float ridge = 92 + 78*std::sin(x*.005f+z*.002f) + 57*std::cos(z*.006f)
                          + 24*std::sin(x*.012f-z*.01f);
        // Keep entry at the same shore but give the camera and a mounted
        // diver room to get completely below the water plane.
        return 66 + hills*ridge*(1-lake) - 275*lake - 175*smooth((lake-.65f)/.35f);
    }
    static float height(float x, float z) {
        float a = std::floor(x/step)*step, b = std::floor(z/step)*step;
        float u = (x-a)/step, v = (z-b)/step;
        const float h10 = vertex(a+step,b), h01 = vertex(a,b+step);
        if (u+v <= 1)
            return (1-u-v)*vertex(a,b) + u*h10 + v*h01;
        return (u+v-1)*vertex(a+step,b+step) + (1-v)*h10 + (1-u)*h01;
    }
};

struct CharacterMotion {
    static constexpr float pi = std::numbers::pi_v<float>;
    static constexpr float dodgeDuration = .75f;
    float x = 0, z = 0, y = Meadow::height(0,0), facing = 0;
    float yaw = 0, pitch = .27f, zoom = 1, vertical = 0, height = 76;
    float miniX = 48, miniZ = -12, miniFacing = 0;
    // Heading is the player's forward axis. Facing can differ during a
    // roll, while riding, or when using the forward-only surface stroke.
    float heading = 0, vx = 0, vz = 0, speed = 0, swimPitch = 0;
    float landing = 0, dodgeLeft = 0, endurance = 100;
    float dodgeAngle = 0, dodgeFacing = 0;
    bool moving = false, walking = false, airborne = false, swimming = false;
    bool sprinting = false, jumpForward = false, landForward = false;
    int forward = 0, strafe = 0, turning = 0, jumpSide = 0;
    bool wasJump = false, wasDodge = false, mounted = false, seated = false, miniMoving = false;
    int emote = -1;
    MountKind mount = MountKind::Generic;
    MovementCue cue = MovementCue::Quiet;
    bool gliding = false, wasGlide = false, charging = false, clinging = false;
    int glideLean = 0;
    bool diving = false, drifting = false, hovering = false;
    float charge = 0, lift = 100, burst = 0, burstAngle = 0, momentum = 0;
    float cadence = 0, skillLeft = 0, skillDuration = 0;
    int skill = 0, skillClip = -1;

    bool riding(MountKind kind) const { return mounted && mount == kind; }
    bool aquatic() const { return riding(MountKind::Skimmer) || riding(MountKind::Turtle); }
    bool flying() const { return riding(MountKind::Skyscale) || riding(MountKind::Griffon); }
    bool supportsSkill(int slot) const {
        if (slot < 1 || slot > 3) return false;
        if (!mounted || slot == 1) return true;
        return aquatic() || riding(MountKind::Warclaw) || riding(MountKind::Beetle) ||
               (riding(MountKind::Skyscale) && slot == 2);
    }
    void changeMount(bool active, MountKind kind = MountKind::Generic) {
        mounted = active;
        mount = active ? kind : MountKind::Generic;
        charge = burst = momentum = skillLeft = cadence = 0;
        skill = 0;
        lift = 100;
        charging = diving = drifting = hovering = clinging = gliding = false;
        if (active) seated = false;
    }

    float waterline() const { return aquatic() ? 0.f : -.48f * height; }
    bool submerged() const { return swimming && y < waterline()-6; }
    bool canPose() const { return !airborne && !swimming && dodgeLeft <= 0; }
    bool groundStride() const {
        return moving && canPose() && !mounted && !seated && landing <= 0 && emote < 0 && !skill;
    }
    bool stroke() const { return !mounted && !skill && swimming && moving && submerged(); }

    int mountClip(const MotionClips& bank) const {
        using enum MountKind;
        int action = -1;
        if (skill == 1) {
            if (mount == Turtle) action = bank.find("ummslam");
            else action = bank.first({"umaengage","ummengage","umaleap","umaengage04"});
        } else if (skill == 2) {
            switch (mount) {
            case Skyscale: action = bank.find("umabreath08"); break;
            case Skimmer: action = bank.find("umashoot"); break;
            case Turtle: action = bank.first({"adshootl","umaengage08"}); break;
            case Warclaw: action = bank.find("umadig"); break;
            case Beetle: action = bank.find("ummtricka08"); break;
            default: break;
            }
        } else if (skill == 3) {
            if (mount == Warclaw) action = bank.find("umapull");
            if (mount == Skimmer) action = bank.find("umatwist");
            if (mount == Turtle) action = bank.first({"adshootr","umaengage08"});
            if (mount == Beetle) action = bank.find("ummtrickb08");
        }
        if (action >= 0) return action;
        if (charging) {
            action = bank.first({charge < .35f ? "ummability04" : "ummability08","ummability04"});
        } else if (burst > 0) {
            switch (mount) {
            case Raptor: action = bank.first({"ummjumpaf04","ummjumpf"}); break;
            case Jackal: action = bank.find(forward < 0 ? "ummdashb" : "ummdash"); break;
            case Warclaw: action = bank.find("ummevadef"); break;
            case Beetle: action = bank.find(burst > .65f ? "ummability04" : "ummability08"); break;
            case Skyscale: action = bank.find(strafe < 0 ? "ummgldrolll" : "ummgldrollr"); break;
            case Griffon: action = bank.find("ummgflapf"); break;
            case Skimmer: action = bank.find("umaroll"); break;
            default: break;
            }
        }
        if (action >= 0) return action;
        if (drifting && moving && bank.find("ummslide") >= 0) return bank.find("ummslide");
        if (hovering) {
            action = bank.first({"ugmhover","ummability08","ummability04"});
            if (action >= 0) return action;
        }
        if (airborne && flying()) {
            if (clinging) action = bank.find("ummwall");
            else if (diving) action = bank.first({"ummglidedf","ummgdivef"});
            else if (vertical > 25) action = bank.first({"ummglideupf","ummgpullupf","ummgflapf"});
            else if (!moving) action = bank.find("ummhover");
            if (action < 0) action = bank.first({"ummglidef","ummhover","ummfallbf08"});
        } else if (airborne) {
            if (vertical > 0)
                action = bank.first({moving ? "ummjumpf" : "ummjump","ummjumpbf","ummjump","ummjumpf"});
            else action = bank.first({moving ? "ummfallf08" : "ummfall08","ummfallbf08","ummfallf","ummfallf08"});
        } else if (landing > 0) {
            action = bank.first({landForward ? "ummlandfs" : "ummlands","ummlandfs","ummlandbfs","ummlandbs"});
        } else if (submerged() && mount == Skimmer) {
            action = bank.first({moving ? "ummsprintcf" : "ummidle","ummsprintf"});
        } else if (!moving && turning) {
            action = turning < 0 ? bank.first({"ummturnl","ummturnl08","ummturnl04"})
                                 : bank.first({"ummturnr","ummturnr08","ummturnr04"});
        }
        if (action >= 0) return action;
        if (moving) {
            if (forward < 0 && bank.find("ummwalkb") >= 0) return bank.find("ummwalkb");
            if (walking && bank.find("ummwalkf") >= 0) return bank.find("ummwalkf");
            if (sprinting && bank.find("ummsprintf") >= 0) return bank.find("ummsprintf");
            return bank.first({"ummrunf","ummsprintf","ummwalkf","ummidle"});
        }
        return bank.first({"ummidle","ummrunf","ummsprintf"});
    }

    const char* sideClip() const {
        if (!strafe) return nullptr;
        if (stroke()) return strafe < 0 ? "uwmswiml" : "uwmswimr";
        if (!groundStride()) return nullptr;
        if (walking) return strafe < 0 ? "ugmwalkl" : "ugmwalkr";
        return strafe < 0 ? "ugmrunl" : "ugmrunr";
    }

    const char* locomotion() const {
        if (gliding) {
            if (burst > 0) return strafe ? (strafe < 0 ? "uamgboostl" : "uamgboostr") : "uamgboostf08";
            if (strafe) return strafe < 0 ? "uamgfalll" : "uamgfallr";
            return glideLean < 0 ? "uamgfallb" : glideLean > 0 ? "uamgfallf" : "uamgfall";
        }
        if (swimming) {
            if (!moving) return "uwmidle";
            if (!submerged()) return "uwmswims";
            if (forward < 0) return "uwmswimb";
            if (!forward && strafe) return sideClip();
            return "uwmswimf";
        }
        if (dodgeLeft > 0) {
            if (forward) return forward > 0 ? "wgmevadef" : "wgmevadeb";
            return strafe < 0 ? "ugmevadel" : "ugmevader";
        }
        if (airborne) {
            if (!jumpForward) return vertical > 0 ? "uamjump" : "uamfall08";
            return vertical > 0 ? "uamjumpf" : "uamfallf08";
        }
        if (landing > 0) return landForward ? "uamlandf" : "uamland";
        if (!moving) {
            if (turning) return turning < 0 ? "ugmturnl" : "ugmturnr";
            return "ugmidle";
        }
        if (forward < 0) return "ugmwalkb";
        if (!forward && strafe) return sideClip();
        return sprinting ? "ugmsprintf" : walking ? "ugmwalkf" : "ugmrunf";
    }

    struct Clips { int primary, side; };
    Clips clips(const MotionClips& names) const {
        if (mounted) return {mountClip(names),-1};
        if (emote >= 0) return {emote,-1};
        int main = -1;
        if (skill) {
            if (skillClip >= 0) return {skillClip,-1};
            const char* dry[] = {"","wgaswinga","wgaspin","wgakick"};
            const char* wet[] = {"","wwacomboha","wwaspin","wwakicka"};
            // Partial rigs can lack a particular action. A skill suppresses
            // the stride layer, so do not ask it for a strafe clip here.
            main = swimming ? names.first({wet[skill],"wwacomboha","uwmidle","uwmswimf"}) :
                              names.first({dry[skill],"wgaswinga","wgakick","ugmidle"});
            return {main,-1};
        }
        if (swimming && !moving && !submerged()) main = names.find("uwmidles");
        if (!gliding && airborne && jumpSide) {
            if (vertical > 0) main = names.find(jumpSide < 0 ? "uamjumpl" : "uamjumpr");
            else main = names.find(jumpSide < 0 ? "uamfalll08" : "uamfallr08");
        }
        if (main < 0) main = names.find(seated ? "chaira" : locomotion());
        if (main < 0 && dodgeLeft > 0 && strafe)
            main = names.find(strafe < 0 ? "wgmevadel" : "wgmevader");
        if (main < 0 && landing > 0) main = names.find(landForward ? "uamlandfs" : "uamlands");
        if (main < 0 && gliding) main = names.first({"uamgfall","mtxhangglide08","uamfallf08"});
        if (main < 0 && swimming) main = names.find("uwmswimf");
        if (main < 0 && groundStride()) main = names.find("ugmrunf");
        if (main < 0) main = names.find("ugmidle");
        const auto* side = sideClip();
        if (!forward || !strafe || !side) return {main,-1};
        if (stroke()) {
            const char* diagonal = forward > 0 ? (strafe < 0 ? "uwmswimq" : "uwmswime")
                                               : (strafe < 0 ? "uwmswimz" : "uwmswimc");
            int i = names.find(diagonal);
            if (i >= 0) return {i,-1};
        }
        return {main,names.find(side)};
    }

    static float groundSpeed(const MovementInput& input) {
        if (input.walk) return 80;
        if (input.forward < 0) return 105;
        if (!input.forward) return 180;
        if (input.sprint) return 400;
        return input.combat ? 210 : 294;
    }
    float strideRate() const {
        const float nominal = forward < 0 ? 105 : walking ? 80 : !forward ? 180 : sprinting ? 294 : 210;
        return std::clamp(speed/nominal,.5f,1.4f);
    }

    void stop() {
        moving = false;
        vx = vz = speed = landing = 0;
        forward = strafe = turning = 0;
    }

    void advance(MovementInput input, float dt) {
        if (!(dt > 0)) return;
        dt = std::min(.1f, dt);
        cue = MovementCue::Quiet;
        const bool jump = input.jump && !wasJump;
        const bool dodge = input.dodge && !wasDodge;
        const bool glide = input.glide && !wasGlide;
        glideLean = input.forward < 0 ? -1 : input.forward > 0 ? 1 : 0;
        wasGlide = input.glide;
        wasJump = input.jump;
        wasDodge = input.dodge;

        const float turn = input.steer ? std::remainder(yaw-heading,2*pi) : input.turn*pi*dt;
        heading = std::remainder(heading+turn,2*pi);
        turning = std::abs(turn) > .001f ? (turn > 0 ? 1 : -1) : 0;
        const float magnitude = std::hypot(input.forward,input.right);
        const bool drive = magnitude > .001f;
        if (!input.freeLook && !input.steer && (drive || turning)) {
            yaw += turn;
            yaw += std::remainder(heading-yaw,2*pi)*(1-std::exp(-10*dt));
        }
        yaw = std::remainder(yaw,2*pi);

        if (supportsSkill(input.skill) && !skill && dodgeLeft <= 0 && !charging &&
            (!airborne || mounted)) {
            skill = input.skill;
            skillClip = -1;
            skillDuration = skillLeft = skill == 1 ? (mounted ? 1.2f : .65f) : .9f;
            cue = swimming ? MovementCue::Stroke : MovementCue::Strike;
            seated = false;
            emote = -1;
        }
        if (dodge && canPose() && !mounted && endurance >= 50) {
            skill = 0;
            cue = MovementCue::Slide;
            endurance -= 50;
            dodgeLeft = dodgeDuration;
            landing = 0;
            dodgeAngle = heading + (drive ? std::atan2(input.right,input.forward) : pi);
            forward = !drive || input.forward < 0 ? -1 : input.forward > 0 ? 1 : 0;
            strafe = forward ? 0 : input.right > 0 ? 1 : -1;
            dodgeFacing = dodgeAngle - (forward < 0 ? pi : strafe*pi/2);
        }
        if (drive || jump || swimming || dodgeLeft > 0 || turning) {
            emote = -1;
            seated = false;
        }
        if (mounted) mountInput(input,drive,jump,dodge,dt);
        else if (airborne && (glide || jump)) {
            gliding = !gliding;
            burst = 0;
            if (gliding) cue = MovementCue::Glide;
        } else if (gliding && dodge && spend(35)) {
            burst = .55f;
            cue = MovementCue::Dash;
        } else if (jump && canPose()) {
            skill = 0;
            cue = MovementCue::Jump;
            airborne = true;
            landing = 0;
            jumpForward = drive && input.forward >= 0;
            jumpSide = drive && !input.forward ? (input.right < 0 ? -1 : 1) : 0;
            vertical = 285;
        }

        // Small steps keep shoreline crossings and the jump arc consistent
        // when the window timer alternates between short and long frames.
        const int steps = std::max(1,int(std::ceil(dt*120)));
        for (int i=0; i<steps; ++i) step(input,drive,dt/steps);
        // Contact sounds follow distance, so they stop at the meadow edge.
        if (!moving || airborne || dodgeLeft > 0 || hovering) cadence = 0;
        else {
            cadence += (swimming ? std::max(100.f,speed) : speed)*dt;
            const float stride = swimming ? 125.f : mounted ? 138.f : walking ? 40.f : 77.f;
            if (cadence >= stride) {
                cadence = std::fmod(cadence,stride);
                if (cue == MovementCue::Quiet)
                    cue = swimming ? MovementCue::Stroke : mounted ? MovementCue::Paw : MovementCue::Step;
            }
        }

        // Follow a point off the player's shoulder with a short catch-up lag.
        const float side = mounted ? 80.f : 45.f, trail = mounted ? 72.f : 14.f;
        float dx = x + side*std::cos(facing) - trail*std::sin(facing) - miniX;
        float dz = z - side*std::sin(facing) - trail*std::cos(facing) - miniZ;
        float distance = std::hypot(dx,dz);
        miniMoving = distance > 4;
        if (miniMoving) {
            miniFacing = std::atan2(dx,dz);
            const float follow = 1-std::exp(-6*dt);
            miniX += dx*follow;
            miniZ += dz*follow;
        } else miniFacing = facing;
    }

private:
    bool spend(float cost) {
        if (endurance < cost) return false;
        endurance -= cost;
        return true;
    }

    void mountInput(const MovementInput& input, bool drive, bool jump, bool dodge, float dt) {
        using enum MountKind;
        auto launch = [&](float impulse) {
            airborne = true;
            landing = 0;
            vertical = impulse;
            cue = flying() ? MovementCue::Flap : MovementCue::Jump;
        };
        if (mount == Springer && canPose()) {
            if (jump || dodge) charging = true;
            if (charging) {
                if (input.jump || input.dodge) charge = std::min(1.f,charge+dt);
                if (!input.jump && !input.dodge) {
                    launch(365+charge*620);
                    charging = false;
                    charge = 0;
                }
            }
            return;
        }
        if (jump && canPose() && mount != Skimmer) launch(flying() ? 230.f : 390.f);
        else if (jump && clinging && spend(40)) {
            clinging = false;
            lift = std::min(100.f,lift+35);
            launch(390);
            burstAngle = heading+pi;
            burst = .28f;
            return;
        }
        if (burst > 0 || !(dodge || (jump && (mount == Griffon || mount == Warclaw)))) return;
        burstAngle = heading + (drive ? std::atan2(input.right,input.forward) : 0);
        switch (mount) {
        case Raptor:
            if (canPose() && spend(50)) { launch(345); burst = .72f; }
            break;
        case Warclaw:
            if (spend(32)) { launch(360); burst = .38f; }
            break;
        case Jackal:
            if (spend(32)) burst = .16f;
            break;
        case Beetle:
            if (spend(60)) { momentum = 1300; burst = 1.2f; }
            break;
        case Griffon:
            if (spend(32)) { launch(285); burst = .62f; }
            break;
        case Skyscale:
            if (spend(45)) { if (!airborne) launch(220); burst = .48f; }
            break;
        case Skimmer:
            if (spend(35)) burst = .65f;
            break;
        case Turtle:
            if (!swimming && lift > 5) launch(365);
            break;
        default: break;
        }
        if (burst > 0) cue = flying() ? MovementCue::Flap : MovementCue::Dash;
    }

    float mountSpeed(const MovementInput& input, bool drive, float dt) {
        using enum MountKind;
        if (charging || clinging) return 0;
        if (burst > 0) {
            if (mount == Jackal) return 2050;
            if (mount == Raptor || mount == Warclaw) return 860;
            if (mount == Skyscale || mount == Skimmer) return 980;
        }
        if (mount == Griffon && airborne) {
            // Bank speed during a dive. Pulling up trades that reserve for height.
            momentum = std::clamp(momentum + dt*(input.dive ? 720.f : input.jump ? -480.f : -95.f),0.f,760.f);
            return (input.walk ? 340.f : 570.f)+momentum;
        }
        if (mount == Beetle) {
            momentum = std::max(0.f,momentum-dt*(input.walk ? 1050.f : drifting ? 50.f : 220.f));
            if (momentum > 0 && (!drive || momentum > 535)) return momentum;
        }
        if (!drive) return 0;
        if (input.walk || input.forward < 0) return 155;
        if (input.combat) return 305;
        switch (mount) {
        case Skimmer: return swimming ? (submerged() ? 365.f : 620.f) : 390.f;
        case Turtle: return swimming ? 205.f : 405.f;
        case Skyscale: return airborne ? 505.f : 415.f;
        case Springer: return 430;
        case Beetle: return 535;
        case Warclaw: return 540;
        case Jackal: return 525;
        default: return 490;
        }
    }

    void airStep(const MovementInput& input, float dt) {
        using enum MountKind;
        diving = flying() && input.dive;
        if (riding(Skyscale)) {
            float target = diving ? -365.f : input.jump && lift > 0 ? 270.f : 0.f;
            if (clinging) target = 0;
            vertical += (target-vertical)*(1-std::exp(-10*dt));
            if (std::abs(vertical) < .1f) vertical = 0;
            lift = std::clamp(lift-vertical*.10f*dt,0.f,100.f);
        } else if (riding(Griffon)) {
            const float target = diving ? -520.f : input.jump && momentum > 20 ? 330.f : -57.f;
            vertical += (target-vertical)*(1-std::exp(-5*dt));
        } else if (gliding) {
            const float target = input.dive ? -185.f : -48.f;
            vertical += (target-vertical)*(1-std::exp(-12*dt));
        } else if (hovering) {
            const float target = riding(Turtle) ? 165.f : 85.f;
            vertical += (target-vertical)*(1-std::exp(-9*dt));
            lift = std::max(0.f,lift-dt*(riding(Turtle) ? 32.f : 22.f));
        } else {
            y -= 440*dt*dt;
            y += vertical*dt;
            vertical = std::max(-1024.f,vertical-880*dt);
            return;
        }
        y += vertical*dt;
    }

    void step(const MovementInput& input, bool drive, float dt) {
        using enum MountKind;
        endurance = std::min(100.f,endurance+(mounted ? 15.f : 5.f)*dt);
        if (skill && (skillLeft -= dt) <= 0) {
            if (skill == 1 && mounted && mount != Turtle) changeMount(false);
            skill = 0;
        }
        if (burst > 0) burst = std::max(0.f,burst-dt);
        drifting = riding(Beetle) && input.dive && !airborne;
        hovering = aquatic() && !swimming && (input.jump || (riding(Turtle) && input.dodge)) && lift > 0;
        if (hovering && !airborne) {
            airborne = true;
            cue = MovementCue::Flap;
        }
        if (!airborne) lift = std::min(100.f,lift+dt*48);
        landing = std::max(0.f,landing-dt);
        const bool roll = dodgeLeft > 0;
        const float rise = float(input.jump)-float(input.dive);
        const bool dash = mounted && burst > 0 && mount != Griffon && mount != Beetle;
        const bool sail = gliding || (riding(Griffon) && airborne);
        const float angle = roll ? dodgeAngle : dash ? burstAngle :
            sail ? heading+.65f*input.right : drive ? heading+std::atan2(input.right,input.forward) : heading;
        const float target = roll ? 400.f : mounted ? mountSpeed(input,drive,dt) :
            gliding ? (burst > 0 ? 560.f : input.forward < 0 ? 115.f : input.forward > 0 ? 350.f : 245.f) :
            !drive ? 0.f : swimming ? 155.f : groundSpeed(input);
        const float dx = target*std::sin(angle)-vx, dz = target*std::cos(angle)-vz;
        // Releasing or reversing a key in midair only steers the jump.
        const float accel = drifting ? 310.f : riding(Beetle) ? (burst > 0 ? 5600.f : 850.f) :
            airborne && !flying() && !gliding ? 520.f : swimming ? 1250.f : drive ? 3100.f : 4800.f;
        const float change = std::hypot(dx,dz);
        const float t = roll || dash || change <= accel*dt ? 1.f : accel*dt/change;
        vx += t*dx;
        vz += t*dz;
        constexpr float limit = Meadow::edge - 96;
        const float elapsed = roll ? std::min(dodgeLeft,dt) : dt;
        x = std::clamp(x+vx*elapsed,-limit,limit);
        z = std::clamp(z+vz*elapsed,-limit,limit);
        if (std::abs(x) >= limit) vx = 0;
        if (std::abs(z) >= limit) vz = 0;
        clinging = riding(Skyscale) && airborne && input.forward > 0 && !input.dive && !dash &&
            ((std::abs(x) >= limit && x*std::sin(heading) > 0) ||
             (std::abs(z) >= limit && z*std::cos(heading) > 0));
        speed = std::hypot(vx,vz);
        moving = speed > .01f;
        if (roll) {
            dodgeLeft = std::max(0.f,dodgeLeft-dt);
            if (dodgeLeft < .00001f) { dodgeLeft = 0; stop(); }
        } else {
            // Quantize actual travel relative to the facing axis into the
            // client's eight sectors, including when sliding along an edge.
            const float along = vz*std::cos(heading)+vx*std::sin(heading);
            const float across = vx*std::cos(heading)-vz*std::sin(heading);
            constexpr float sector = .38268343f; // sin(pi/8)
            forward = std::abs(along) > sector*speed ? (along > 0 ? 1 : -1) : 0;
            strafe = std::abs(across) > sector*speed ? (across > 0 ? 1 : -1) : 0;
            walking = mounted ? input.walk : forward < 0 || speed < 105;
            sprinting = forward > 0 && speed >= (mounted ? 380.f : 280.f);
        }

        const float floor = Meadow::height(x,z);
        if (airborne) {
            airStep(input,dt);
            if (y <= floor) {
                airborne = gliding = diving = clinging = false;
                if (!mounted || mount == Griffon) burst = momentum = 0;
                cue = MovementCue::Land;
                // Choose once at contact. Residual air velocity after a
                // key release should not play one frame of a running land.
                landForward = drive && forward > 0;
                landing = landForward ? .14f : .22f;
            }
        }
        float tilt = flying() && airborne ? std::clamp(vertical*.001f,-.48f,.3f) : 0;
        if (floor < waterline() && (!airborne || y <= waterline())) {
            if (mounted && !aquatic()) changeMount(false);
            airborne = gliding = hovering = false;
            vertical = landing = dodgeLeft = 0;
            if (!swimming) {
                cue = MovementCue::Splash;
                skill = 0;
                y = waterline();
            }
            swimming = true;
            const float oldY = y;
            const float sink = riding(Turtle) && !input.jump ? 70.f : 0.f;
            y = std::clamp(y+(rise*(mounted ? 195.f : 145.f)-sink)*dt,floor,waterline());
            if (oldY >= waterline()-6 && submerged()) cue = MovementCue::Stroke;
            if (submerged() && y != oldY && rise != 0) {
                tilt = std::atan2((y-oldY)/dt,speed);
                moving = true;
            }
        } else {
            swimming = false;
            if (!airborne) { y = floor; vertical = 0; }
        }
        swimPitch += (tilt-swimPitch)*(1-std::exp(-12*dt));
        float goal = heading;
        if (roll) goal = dodgeFacing;
        else if (mounted && moving && forward >= 0 && !drifting && !riding(Skyscale)) goal = std::atan2(vx,vz);
        else if (!mounted && swimming && !submerged() && moving) goal = std::atan2(vx,vz);
        facing += std::clamp(std::remainder(goal-facing,2*pi),-dt*12,dt*12);
        facing = std::remainder(facing,2*pi);
    }
};

} // namespace castlemist::gw2bgfxview::detail
