#pragma once

#include "castlemist/render/gw2bgfx_view.h"

#include <algorithm>
#include <cmath>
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
};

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
        return 66 + hills*ridge*(1-lake) - 275*lake;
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

    float waterline() const { return -.48f * height; }
    bool submerged() const { return swimming && y < waterline()-6; }
    bool canPose() const { return !airborne && !swimming && dodgeLeft <= 0; }
    bool groundStride() const {
        return moving && canPose() && !mounted && !seated && landing <= 0 && emote < 0;
    }
    bool stroke() const { return swimming && moving && submerged(); }

    const char* sideClip() const {
        if (!strafe) return nullptr;
        if (stroke()) return strafe < 0 ? "uwmswiml" : "uwmswimr";
        if (!groundStride()) return nullptr;
        if (walking) return strafe < 0 ? "ugmwalkl" : "ugmwalkr";
        return strafe < 0 ? "ugmrunl" : "ugmrunr";
    }

    const char* locomotion() const {
        if (swimming) {
            if (!moving) return "uwmidle";
            if (!submerged()) return "uwmswims";
            if (forward < 0) return "uwmswimb";
            if (!forward && strafe) return sideClip();
            return "uwmswimf";
        }
        if (mounted) {
            if (airborne) return vertical > 0 ? "ummjumpf" : "ummfallf08";
            return !moving ? "ummidle" : walking ? "ummwalkf" : "ummrunf";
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
        if (emote >= 0) return {emote,-1};
        int main = -1;
        if (swimming && !moving && !submerged()) main = names.find("uwmidles");
        if (!mounted && airborne && jumpSide) {
            if (vertical > 0) main = names.find(jumpSide < 0 ? "uamjumpl" : "uamjumpr");
            else main = names.find(jumpSide < 0 ? "uamfalll08" : "uamfallr08");
        }
        if (main < 0) main = names.find(seated ? "chaira" : locomotion());
        if (main < 0 && dodgeLeft > 0 && strafe)
            main = names.find(strafe < 0 ? "wgmevadel" : "wgmevader");
        if (main < 0 && landing > 0) main = names.find(landForward ? "uamlandfs" : "uamlands");
        if (main < 0 && mounted) main = names.find("ummidle");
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
        const bool jump = input.jump && !wasJump;
        const bool dodge = input.dodge && !wasDodge;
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

        if (dodge && canPose() && !mounted && endurance >= 50) {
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
        if (jump && canPose()) {
            airborne = true;
            landing = 0;
            jumpForward = drive && input.forward >= 0;
            jumpSide = drive && !input.forward ? (input.right < 0 ? -1 : 1) : 0;
            vertical = mounted ? 390.f : 285.f;
        }

        // Small steps keep shoreline crossings and the jump arc consistent
        // when the window timer alternates between short and long frames.
        const int steps = std::max(1,int(std::ceil(dt*120)));
        for (int i=0; i<steps; ++i) step(input,drive,dt/steps);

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
    void step(const MovementInput& input, bool drive, float dt) {
        endurance = std::min(100.f,endurance+5*dt);
        landing = std::max(0.f,landing-dt);
        const bool roll = dodgeLeft > 0;
        const float rise = float(input.jump)-float(input.dive);
        const float angle = roll ? dodgeAngle : drive ? heading+std::atan2(input.right,input.forward) : heading;
        const float target = roll ? 400.f : !drive ? 0.f :
            mounted ? (input.walk ? 170.f : 490.f) : swimming ? 155.f : groundSpeed(input);
        const float dx = target*std::sin(angle)-vx, dz = target*std::cos(angle)-vz;
        // Releasing or reversing a key in midair only steers the jump.
        const float accel = airborne ? 520.f : swimming ? 1250.f : drive ? 3100.f : 4800.f;
        const float change = std::hypot(dx,dz);
        const float t = roll || change <= accel*dt ? 1.f : accel*dt/change;
        vx += t*dx;
        vz += t*dz;
        constexpr float limit = Meadow::edge - 96;
        const float elapsed = roll ? std::min(dodgeLeft,dt) : dt;
        x = std::clamp(x+vx*elapsed,-limit,limit);
        z = std::clamp(z+vz*elapsed,-limit,limit);
        if (std::abs(x) >= limit) vx = 0;
        if (std::abs(z) >= limit) vz = 0;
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
            sprinting = forward > 0 && speed >= 280;
        }

        const float floor = Meadow::height(x,z);
        if (airborne) {
            y += vertical*dt - 440*dt*dt;
            vertical = std::max(-1024.f,vertical-880*dt);
            if (y <= floor) {
                airborne = false;
                // Choose once at contact. Residual air velocity after a
                // key release should not play one frame of a running land.
                landForward = drive && forward > 0;
                if (!mounted) landing = landForward ? .14f : .22f;
            }
        }
        float tilt = 0;
        if (floor < waterline() && (!airborne || y <= waterline())) {
            airborne = mounted = false;
            vertical = landing = dodgeLeft = 0;
            if (!swimming) y = waterline();
            swimming = true;
            const float oldY = y;
            y = std::clamp(y+rise*115*dt,floor,waterline());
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
        else if (mounted || (swimming && !submerged())) goal = moving ? std::atan2(vx,vz) : facing;
        facing += std::clamp(std::remainder(goal-facing,2*pi),-dt*12,dt*12);
        facing = std::remainder(facing,2*pi);
    }
};

} // namespace castlemist::gw2bgfxview::detail
