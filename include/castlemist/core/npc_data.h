#pragma once

// Versioned, bounded readers for the client-reflected NPC-adjacent data.
// Scene text resources do not establish dialogue speaker ownership.
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace castlemist::npc {
constexpr uint32_t species_type = 67;
using Guid = std::array<uint8_t, 16>;
std::string guid_hex(const Guid& guid); // raw serialized bytes, not a Windows GUID string
bool nonzero_guid(const Guid& guid);

struct SceneSpecies {
    Guid species{};
    uint64_t name_token = 0, model_token = 0, variant_token = 0;
};
struct SceneText {
    uint64_t token = 0;
    uint32_t index = 0, voice_id = 0;
    std::wstring inline_text;
};
struct Scene {
    bool supported = false;
    std::vector<SceneSpecies> species;
    std::vector<SceneText> text; // scene resources, NOT a species-to-speaker relation
};
Scene read_scene(const std::vector<uint8_t>& bytes);

struct TextManifest {
    uint32_t span = 0;
    std::vector<std::vector<uint32_t>> languages;
    uint32_t file_for(uint32_t text_id, size_t slot) const;
};
struct VoiceMapping { uint32_t text_id, voice_id; };
TextManifest read_manifest(const std::vector<uint8_t>& bytes);
std::vector<VoiceMapping> read_voices(const std::vector<uint8_t>& bytes);
std::vector<std::vector<uint32_t>> read_bank_index(const std::vector<uint8_t>& bytes);

struct TextRecord { uint32_t slot = 0; bool locked = false; std::wstring text; };
// Remove optional plural suffixes from one display name. Preserve unknown tags.
std::wstring singular_name(std::wstring text);
std::vector<TextRecord> read_raw_strings(const std::vector<uint8_t>& bytes, uint32_t max_slots);

// These point into the given decoded pack, not to archive offsets. No signature
// scanning or voiceId-as-File-ID fallback; unsupported or external data is skipped.
struct VoiceClip { uint32_t voice_id, record; size_t offset, size; };
std::vector<VoiceClip> read_voice_clips(const std::vector<uint8_t>& bytes);
} // namespace castlemist::npc
