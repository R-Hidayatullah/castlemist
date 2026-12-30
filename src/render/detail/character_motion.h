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
    float x = 0, z = 0, y = Meadow::height(0,0), facing = 0;
    float yaw = 0, pitch = .27f, zoom = 1, vertical = 0, height = 76;
    float miniX = 48, miniZ = -12, miniFacing = 0;
    bool moving = false, walking = false, airborne = false, swimming = false;
    bool backward = false, sprinting = false;
    int strafe = 0;
    bool wasJump = false, mounted = false, seated = false, miniMoving = false;
    int emote = -1;

    float waterline() const { return -.48f * height; }
    bool submerged() const { return swimming && y < waterline()-6; }
    bool canPose() const { return !airborne && !swimming; }

    const char* locomotion() const {
        if (swimming) {
            if (!moving) return "uwmidle";
            if (!submerged()) return "uwmswims";
            if (backward) return "uwmswimb";
            if (strafe) return strafe < 0 ? "uwmswiml" : "uwmswimr";
            return "uwmswimf";
        }
        if (mounted) {
            if (airborne) return vertical > 0 ? "ummjumpf" : "ummfallf08";
            return !moving ? "ummidle" : walking ? "ummwalkf" : "ummrunf";
        }
        if (airborne) {
            if (!moving || backward) return vertical > 0 ? "uamjump" : "uamfall08";
            return vertical > 0 ? "uamjumpf" : "uamfallf08";
        }
        if (!moving) return "ugmidle";
        if (backward) return "ugmwalkb";
        if (strafe < 0) return walking ? "ugmwalkl" : "ugmrunl";
        if (strafe > 0) return walking ? "ugmwalkr" : "ugmrunr";
        return sprinting ? "ugmsprintf" : walking ? "ugmwalkf" : "ugmrunf";
    }

    void advance(MovementInput input, float dt) {
        if (!(dt > 0)) return;
        dt = std::min(.1f, dt);
        const bool jump = input.jump && !wasJump;
        wasJump = input.jump;
        const float magnitude = std::hypot(input.forward, input.right);
        moving = magnitude > .001f;
        // The client's three 8-way ground tables share the backward walk
        // states, and the sprint table shares the two sideways run states.
        const bool directional = !mounted && (!swimming || submerged());
        backward = directional && input.forward < 0;
        strafe = directional && input.forward == 0 && moving ? (input.right < 0 ? -1 : 1) : 0;
        walking = input.walk || backward;
        sprinting = input.sprint && input.forward > 0 && !walking;
        if (moving || jump || swimming) {
            emote = -1;
            seated = false;
        }
        if (jump && !airborne && !swimming) {
            airborne = true;
            vertical = mounted ? 390.f : 285.f;
        }
        if (moving) {
            const float speed = mounted ? (walking ? 170.f : 490.f) :
                                swimming ? 155.f : walking ? 90.f : sprinting ? 315.f : 235.f;
            const float angle = yaw + std::atan2(input.right, input.forward);
            const float heading = strafe ? yaw : backward ? angle-pi : angle;
            facing += std::clamp(std::remainder(heading-facing, 2*pi), -dt*12, dt*12);
            constexpr float limit = Meadow::edge - 96;
            const float oldX = x, oldZ = z;
            x = std::clamp(x + std::sin(angle)*dt*speed, -limit, limit);
            z = std::clamp(z + std::cos(angle)*dt*speed, -limit, limit);
            moving = std::hypot(x-oldX, z-oldZ) > .001f;
        }

        float floor = Meadow::height(x,z);
        if (airborne) {
            y += vertical*dt - 440*dt*dt;
            vertical -= 880*dt;
            if (y <= floor) airborne = false;
        }
        if (floor < waterline() && (!airborne || y <= waterline())) {
            airborne = false;
            mounted = false;
            vertical = 0;
            if (!swimming) y = waterline();
            swimming = true;
            const float rise = float(input.jump)-float(input.dive);
            y = std::clamp(y + rise*115*dt, floor, waterline());
            moving |= rise != 0;
        } else {
            swimming = false;
            if (!airborne) { y = floor; vertical = 0; }
        }

        // Follow a point off the player's shoulder with a short catch-up lag.
        const float side = mounted ? 80.f : 45.f, trail = mounted ? 72.f : 14.f;
        float dx = x + side*std::cos(facing) - trail*std::sin(facing) - miniX;
        float dz = z - side*std::sin(facing) - trail*std::cos(facing) - miniZ;
        float distance = std::hypot(dx,dz);
        miniMoving = distance > 4;
        if (miniMoving) {
            miniFacing = std::atan2(dx,dz);
            const float follow = std::min(1.f, dt*6);
            miniX += dx*follow;
            miniZ += dz*follow;
        } else miniFacing = facing;
    }
};

} // namespace castlemist::gw2bgfxview::detail
