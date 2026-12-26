#pragma once
#include "castlemist/core/npc_data.h"
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>

namespace castlemist::npc {
using Progress = std::function<void(const char*, size_t, size_t)>;
struct AssetRef { uint32_t file_id=0, base_id=0; std::string kind; };
struct SceneRef {
    AssetRef source;
    SceneSpecies resource;
    // Shared across matching species, never attributed to an individual speaker.
    std::shared_ptr<const std::vector<SceneText>> lines;
};
struct Species {
    uint32_t uid=0;
    Guid guid{};
    AssetRef source;
    std::vector<std::string> labels; // local fixup strings, not verified names
    std::vector<AssetRef> assets;
    std::vector<SceneRef> scenes;
};
struct Catalog {
    std::string path;
    std::filesystem::file_time_type stamp;
    uint64_t archive_size=0;
    std::vector<Species> species;
    TextManifest manifest;
    bool ambiguous_manifest=false;
    std::vector<VoiceMapping> voices;
    std::vector<std::vector<uint32_t>> banks;
    size_t skipped=0, unresolved=0, unclassified=0, unsupported_scenes=0;
};
struct TextHit {
    uint32_t text_id=0;
    AssetRef source;
    std::wstring text;
    bool locked=false;
    std::vector<uint32_t> voice_ids;
};
struct TextResults { std::vector<TextHit> rows; size_t locked=0, skipped=0; bool limited=false; };
struct VoiceHit { AssetRef source; uint32_t voice_id=0, record=0; size_t size=0; };
struct VoiceResults { std::vector<VoiceHit> rows; size_t skipped=0; bool limited=false; };
Catalog scan(const std::string& dat, const std::filesystem::path& index, bool scenes,
             const Progress& progress={}, const std::atomic<bool>* cancel=nullptr);
bool current(const Catalog& c, const std::string& path) noexcept;
// Lookup exact text ID or search raw, readable strings in one manifest slot.
TextResults search_text(const Catalog& c, size_t slot, const std::wstring& query,
                        const Progress& progress={}, const std::atomic<bool>* cancel=nullptr);
VoiceResults find_voice(const Catalog& c, size_t slot, std::vector<uint32_t> ids,
                        const Progress& progress={}, const std::atomic<bool>* cancel=nullptr);
std::vector<uint8_t> load_clip(const Catalog& c, const VoiceHit& hit);
} // namespace castlemist::npc
