/// @file
/// @brief MODL packfile to renderable ModelPreview.

#include "internal.h"
#include "prop_texture_cache.h"
#include "castlemist/extract/model_effects.h"
#include "castlemist/extract/composite.h"
#include "castlemist/extract/dye.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

#include <span>
#include "castlemist/native/cmp_decompress_method0.hpp"
#include "castlemist/core/packfile.h"

namespace castlemist::extract {

void copy_effects(const model::CloudSystem& fx, const model::Skeleton& rig, ModelPreview& out) {
    // Particle clouds + effect lights. Resolve each bone token64 to a joint index
    // via the same name->token hash the skeleton uses, so emitters/lights attach
    // to the right bone (bind-pose position).
    std::unordered_map<uint64_t, int> tokToJoint;
    for (size_t j = 0; j < rig.bones.size(); ++j)
        tokToJoint[castlemist::model::tokenizeBoneName(rig.bones[j].name)] = static_cast<int>(j);
    auto resolveBone = [&](uint64_t tok) -> int {
        if (!tok) return -1;
        auto it = tokToJoint.find(tok);
        return it == tokToJoint.end() ? -1 : it->second;
    };
    auto copy2 = [](const float s[2], float d[2]) { d[0]=s[0]; d[1]=s[1]; };
    for (const auto& c : fx.clouds) {
        ParticleCloudCPU pc;
        pc.materialIndex = c.materialIndex; pc.flags = c.flags; pc.fvf = c.fvf; pc.drag = c.drag;
        for (int k = 0; k < 3; ++k) { pc.acceleration[k]=c.acceleration[k]; pc.velocity[k]=c.velocity[k]; }
        pc.emitterIndices = c.emitterIndices;
        pc.boneJoint = resolveBone(c.bone);
        out.clouds.push_back(std::move(pc));
    }
    for (const auto& e : fx.emitters) {
        ParticleEmitterCPU em;
        em.visBone = e.bone;
        em.spawnPeriod = e.spawnPeriod; em.spawnProbability = e.spawnProbability;
        copy2(e.spawnGroupSize, em.spawnGroupSize); copy2(e.spawnRadius, em.spawnRadius); copy2(e.lifetime, em.lifetime);
        em.spawnShape = e.spawnShape; em.drag = e.drag;
        for (int r=0;r<4;++r){ copy2(e.velocity[r],em.velocity[r]); copy2(e.acceleration[r],em.acceleration[r]); }
        for (int r=0;r<2;++r) for (int c=0;c<4;++c){ em.colorBegin[r][c]=e.colorBegin[r][c]; em.colorEnd[r][c]=e.colorEnd[r][c]; }
        em.colorPeriod = e.colorPeriod; copy2(e.colorFalloff, em.colorFalloff);
        copy2(e.spawnWindEmit, em.spawnWindEmit); copy2(e.spawnWindSpeed, em.spawnWindSpeed); em.windInfluence = e.windInfluence;
        em.opacityCurve = e.opacityCurve; em.scaleCurve = e.scaleCurve;
        em.opacityCurvePreset = e.opacityCurvePreset; em.scaleCurvePreset = e.scaleCurvePreset;
        em.emitterFlags = e.emitterFlags; em.flags = e.flags;
        for (int k=0;k<12;++k) em.transform[k]=e.transform[k]; em.hasTransform = e.hasTransform;
        em.hasPlane = e.hasPlane; em.alignmentType = e.alignmentType;
        for (int k=0;k<3;++k) em.alignmentDir[k]=e.alignmentDir[k];
        copy2(e.rotationInitial, em.rotationInitial); copy2(e.rotationChange, em.rotationChange); em.rotationDrag = e.rotationDrag;
        for (int r=0;r<2;++r){ copy2(e.scaleInitial[r],em.scaleInitial[r]); copy2(e.scaleChange[r],em.scaleChange[r]); }
        for (int k=0;k<4;++k) em.texCoordRect[k]=e.texCoordRect[k];
        em.flipbook.present = e.flipbook.present; em.flipbook.columns = e.flipbook.columns;
        em.flipbook.rows = e.flipbook.rows; em.flipbook.count = e.flipbook.count;
        em.flipbook.start = e.flipbook.start; em.flipbook.fps = e.flipbook.fps;
        em.hasMesh = e.hasMesh; em.meshFileId = e.meshFileId;
        em.boneJoint = resolveBone(e.bone);
        out.emitters.push_back(std::move(em));
    }
    for (const auto& L : fx.lights) {
        EffectLightCPU lc;
        for (int k=0;k<3;++k) lc.color[k]=L.color[k];
        lc.intensity = L.intensity; lc.nearDistance = L.nearDistance; lc.farDistance = L.farDistance;
        lc.boneJoint = resolveBone(L.bone);
        if (lc.boneJoint >= 0 && lc.boneJoint < (int)out.joints.size())
            for (int k=0;k<3;++k) lc.pos[k] = out.joints[lc.boneJoint].pos[k];
        out.effectLights.push_back(std::move(lc));
    }
}

std::vector<uint8_t> load_modl_bytes_by_fileid(Gw2Dat& dat, uint32_t fileId); // defined below
std::shared_ptr<ModelPreview> build_model_preview(const std::vector<uint8_t>& modl_bytes, Gw2Dat& dat,
                                                   const nlohmann::json& tpl, bool want_game, uint32_t base_id,
                                                   PropTextureCache* props) {
    castlemist::model::Model model;
    try {
        model = castlemist::model::Extractor(modl_bytes, tpl).extract();
    } catch (const std::exception&) {
        return nullptr;
    }
    if (model.meshes.empty()) {
        return nullptr;
    }

    auto out = std::make_shared<ModelPreview>();

    // Resolve an external skeleton reference up front, before the mesh loop, so
    // BOTH the vertex skin bindings and the joint list bind to the right rig. A
    // .modl with no inline skeleton points at another model's rig by fileId
    // (Skeleton.fileReference); Granny keys bones by name, so we load that rig,
    // then re-map every mesh's boneBindings token -> external bone index (gw2model
    // resolved them against the absent inline skeleton, leaving them all -1).
    // Without this the mesh stays unskinned AND gets no joints -- the visible
    // "shared skeleton" failure. `skel` then feeds the joint list below.
    castlemist::model::Model extRig;                              // storage kept alive for the joints section
    const castlemist::model::Skeleton* skel = &model.skeleton;
    if (!props && model.skeleton.bones.empty() && model.skeleton.externalRef != 0) {
        try {
            std::vector<uint8_t> rigBytes = load_modl_bytes_by_fileid(dat, model.skeleton.externalRef);
            if (!rigBytes.empty()) {
                extRig = castlemist::model::Extractor(rigBytes, tpl).extract();
                if (!extRig.skeleton.bones.empty()) {
                    skel = &extRig.skeleton;
                    if (model.anim.imports.empty()) model.anim.imports = std::move(extRig.anim.imports);
                    std::unordered_map<uint64_t, int> tokMap;
                    for (size_t i = 0; i < extRig.skeleton.bones.size(); ++i)
                        tokMap[castlemist::model::tokenizeBoneName(extRig.skeleton.bones[i].name)] = (int)i;
                    for (auto& mesh : model.meshes) {
                        mesh.boneBindingSkelIndex.assign(mesh.boneBindings.size(), -1);
                        for (size_t k = 0; k < mesh.boneBindings.size(); ++k) {
                            auto it = tokMap.find(model::bindingToken(mesh, k, model.meshes));
                            if (it != tokMap.end()) mesh.boneBindingSkelIndex[k] = it->second;
                        }
                    }
                }
            }
        } catch (const std::exception&) { /* leave unresolved; info panel still shows the ref */ }
    }

    std::map<uint32_t, int> tex_cache; // fileId -> index into out->textures (-1 = tried, failed)
    auto get_texture = [&](uint32_t fileId) -> int {
        if (fileId == 0) return -1;
        auto it = tex_cache.find(fileId);
        if (it != tex_cache.end()) return it->second;
        ModelTextureCPU tex;
        int idx = -1;
        if (props) {
            if (auto shared = props->get(dat,fileId)) {
                idx = int(out->propTextures.size());
                out->propTextures.push_back(std::move(shared));
            }
        } else if (decode_texture_by_fileid(dat, fileId, tex)) {
            idx = static_cast<int>(out->textures.size());
            out->textures.push_back(std::move(tex));
        }
        tex_cache[fileId] = idx;
        return idx;
    };

    // Null filenames on fitted pieces name channels of a runtime composite.
    // An atlas and its source sheet can be bound separately on the same model.
    std::shared_ptr<const composite::Catalog> catalog;
    const composite::Component* piece = nullptr;
    int race = -1;
    std::array<int, 3> atlases{-1, -1, -1};
    std::array<bool, 3> attempted{};
    auto get_atlas = [&](int channel) {
        if (!base_id || channel < 0) return -1;
        if (!catalog) {
            catalog = composite::catalog(dat);
            piece = composite::findModel(dat, *catalog, base_id, race);
        }
        if (piece && !attempted[channel]) {
            attempted[channel] = true;
            auto atlas = composite::assemble(dat, *catalog, *piece, race, channel);
            if (!atlas.texture.rgba.empty()) {
                atlases[channel] = int(out->textures.size());
                out->textures.push_back(std::move(atlas.texture));
            }
        }
        return atlases[channel];
    };

    std::optional<MountDyes> mount;
    // Materials: decode textures, classify diffuse vs normal, detect effects.
    for (const auto& m : model.materials) {
        ModelMaterialCPU mat;
        mat.index = m.index;
        std::vector<int> textures;
        long bestDiffuseArea = -1, bestNormalArea = -1;
        for (const auto& tex : m.textures) {
            int ti = tex.fileId ? get_texture(tex.fileId) : get_atlas(composite::channel(tex.blitId));
            textures.push_back(ti);
            mat.textureFileIds.push_back(ti < 0 ? tex.fileId : out->material_texture(ti)->fileId);
            if (ti < 0) continue;
            const ModelTextureCPU& t = *out->material_texture(ti);
            long area = static_cast<long>(t.width) * t.height;
            if (t.isNormal) {
                if (area > bestNormalArea) { bestNormalArea = area; mat.normalTex = ti; }
            } else {
                if (area > bestDiffuseArea) { bestDiffuseArea = area; mat.diffuseTex = ti; }
            }
        }
        // MODL-side transparency hint for the RECONSTRUCTION path only (the
        // game-shader path below overwrites `isEffect` from the real bgfx blend
        // word). `sortLayer` does not exist on ModelMaterialDataV65 -- the field is
        // `sortOrder` -- so the old `m.sortLayer > 0` half of this test was dead and
        // the hint never fired. Use sortOrder, which is what the file actually
        // carries; materialFlags bit 0 alone is not enough (verified on 291977: the
        // solid jade rods carry it too).
        bool flaggedTranslucent = (m.materialFlags & 0x1u) != 0 && (m.sortOrder > 0 || m.sortLayer > 0);
        if (flaggedTranslucent) {
            mat.isEffect = true;
        } else if (mat.diffuseTex >= 0 && !want_game) {
            // Pixel guess ONLY on the fast map-scene path (want_game=false), where
            // we won't get the material's real bgfx render state. On the
            // single-model path the authoritative blend word below decides, so we
            // skip this leaky heuristic -- it was the source of opaque weapon/armor/
            // mount skins being wrongly forced into the effect glow shader.
            mat.isEffect = looks_like_effect(out->material_texture(mat.diffuseTex)->rgba);
        }
        // A single plausible [0,1] color constant becomes the material tint.
        if (m.constants.size() == 1) {
            const float* v = m.constants[0].value;
            if (v[0] >= 0 && v[0] <= 1 && v[1] >= 0 && v[1] <= 1 && v[2] >= 0 && v[2] <= 1) {
                for (int k = 0; k < 4; ++k) mat.tint[k] = v[k];
            }
        }
        bool matIsEffect = mat.isEffect; // captured before the move below

        // Real game shaders (bgfx DXBC from the material's AMAT), for the
        // "Shader" render mode. Map props defer this until the user asks for
        // the game shaders. Pass the effect
        // flag so translucent materials pick the AMAT's transparent variant.
        GameMaterial gm;
        if (want_game) {
            gm = extract_game_material(dat, tpl, m, textures, matIsEffect);
        }
        if (gm.ok) {
            for (const auto& uniform : gm.psUniforms) {
                int row = mount_dye_row(uniform.name);
                if (row < 0 || !base_id) continue;
                if (!mount) mount = MountDyes{db::default_dyes(base_id, L"")};
                if (auto value = mount->row(row)) {
                    GameConstOverride dye;
                    dye.byteOff = uniform.byteOff;
                    std::copy(value->begin(), value->end(), dye.value);
                    gm.psConsts.push_back(dye);
                }
            }
            // Prefer the diffuse/albedo texture the real PS actually samples
            // (resolved from its own sampler bindings) over the "biggest
            // non-normal-format texture this material references" guess
            // above -- a material can reference textures (masks, lightmaps,
            // detail maps) that the largest-area heuristic can pick by
            // mistake even though the shader never binds them as albedo.
            int bestSlotTex = -1;
            long bestSlotArea = -1;
            for (const auto& s : gm.samplers) {
                if (s.global != 0 || s.gameTex < 0) continue;
                const auto* source = out->material_texture(s.gameTex);
                if (!source) continue;
                const ModelTextureCPU& t = *source;
                if (t.isNormal) continue;
                long area = static_cast<long>(t.width) * t.height;
                if (area > bestSlotArea) { bestSlotArea = area; bestSlotTex = s.gameTex; }
            }
            if (bestSlotTex >= 0) mat.diffuseTex = bestSlotTex;
            mat.renderState = gm.renderState;
            mat.hasRenderState = true;
            // The real shader's own bgfx blend word is authoritative: nonzero =>
            // the material is genuinely drawn blended (glow / glass / foliage);
            // zero => it is opaque. Trust it in BOTH directions -- combined with
            // the MODL translucent flag as an OR (either real signal counts), but
            // NO pixel guessing -- so an opaque skin whose diffuse merely *looks*
            // masky is no longer rendered as an effect blob.
            uint32_t blendBits = static_cast<uint32_t>((gm.renderState >> 12) & 0xffffu);
            mat.isEffect = (blendBits != 0) || flaggedTranslucent;
        }

        out->materials.push_back(std::move(mat));
        if (want_game) out->gameMaterials.push_back(std::move(gm));
    }

    // Meshes: convert to GVertex + compute overall bounds.
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    const bool detailed = std::any_of(model.meshes.begin(), model.meshes.end(), [](const auto& m) {
        return !m.lodProxy && !m.indices.empty() && !m.vertices.empty();
    });
    for (const auto& src : model.meshes) {
        if (detailed && src.lodProxy) continue;
        ModelMeshCPU mesh;
        mesh.sourceIndex = src.sourceIndex;
        mesh.visBone = src.visBone;
        mesh.materialIndex = src.materialIndex;
        mesh.fvf = src.fvf;
        mesh.vertexCount = src.vertexCount;
        mesh.hasTangents = src.hasTangents;
        // Smooth-skin only if the mesh has per-vertex blend data AND its bindings
        // resolved to bones.
        int resolved = 0;
        for (int bi : src.boneBindingSkelIndex) if (bi >= 0) ++resolved;
        const auto& bmap = src.boneBindingSkelIndex;
        bool smoothSkin = src.hasSkin && !bmap.empty() && resolved > 0;
        // Rigid single-bone attach: weapon blades / rigid props carry no per-vertex
        // weights (hasSkin=false), but the whole sub-mesh binds to ONE bone via its
        // single boneBinding. Without this they get pinned to bone 0 (root) and drift
        // off / separate from the hand as the rig animates. Bind every vertex to that
        // bone so the piece follows its attach bone (assembling into the pose).
        int rigidBone = -1;
        if (!smoothSkin && resolved > 0)
            for (int bi : bmap) if (bi >= 0) { rigidBone = bi; break; }
        mesh.hasSkin = smoothSkin || (rigidBone >= 0);
        castlemist::model::describeFvf(src.fvf, &mesh.stride);
        mesh.vertices.reserve(src.vertices.size());
        for (const auto& v : src.vertices) {
            GVertex g{v.px, v.py, v.pz, v.nx, v.ny, v.nz, v.tx, v.ty, v.tz, v.bx, v.by, v.bz, v.u, v.v};
            g.rgba = v.rgba;
            for (int c = 0; c < 7; ++c) { g.uv1[c][0] = v.uv[c][0]; g.uv1[c][1] = v.uv[c][1]; }
            if (smoothSkin) {
                for (int c = 0; c < 4; ++c) {
                    int raw = v.boneIdx[c];
                    int sk = (raw >= 0 && raw < static_cast<int>(bmap.size())) ? bmap[raw] : -1;
                    g.bidx[c] = static_cast<uint32_t>(sk >= 0 ? sk : 0);
                    g.bwt[c] = (sk >= 0) ? v.boneWt[c] : 0.0f;
                }
                float s = g.bwt[0] + g.bwt[1] + g.bwt[2] + g.bwt[3];
                if (s > 1e-6f) { for (int c = 0; c < 4; ++c) g.bwt[c] /= s; }
                else { g.bwt[0] = 1; g.bwt[1] = g.bwt[2] = g.bwt[3] = 0; }
            } else if (rigidBone >= 0) {
                g.bidx[0] = static_cast<uint32_t>(rigidBone);
                g.bidx[1] = g.bidx[2] = g.bidx[3] = 0;
                g.bwt[0] = 1.0f; g.bwt[1] = g.bwt[2] = g.bwt[3] = 0.0f;
            }
            mesh.vertices.push_back(g);
            lo[0] = std::min(lo[0], v.px); lo[1] = std::min(lo[1], v.py); lo[2] = std::min(lo[2], v.pz);
            hi[0] = std::max(hi[0], v.px); hi[1] = std::max(hi[1], v.py); hi[2] = std::max(hi[2], v.pz);
        }
        mesh.indices = src.indices;
        mesh.lodIndices = src.lods;   // extra LOD index buffers (same verts)
        out->totalVerts += static_cast<uint32_t>(mesh.vertices.size());
        out->totalTris += static_cast<uint32_t>(mesh.indices.size() / 3);
        out->meshes.push_back(std::move(mesh));
    }
    if (out->totalVerts == 0) {
        return nullptr;
    }

    for (int i = 0; i < 3; ++i) out->center[i] = (lo[i] + hi[i]) * 0.5f;
    float ext[3] = {hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]};
    out->radius = 0.5f * std::sqrt(ext[0] * ext[0] + ext[1] * ext[1] + ext[2] * ext[2]);
    if (out->radius < 1e-3f) out->radius = 1.0f;
    // Map props are drawn in their static pose. Leave external animation
    // banks, effects, and cloth to the single-model preview.
    if (props) {
        if (want_game) return out; // game samplers also need the auxiliary masks
        // Drop auxiliary masks that the two-texture prop shader never binds.
        std::vector<bool> used(out->propTextures.size());
        for (const auto& mat : out->materials) {
            if (mat.diffuseTex>=0) used[mat.diffuseTex]=true;
            if (!mat.isEffect && mat.normalTex>=0) used[mat.normalTex]=true;
        }
        for (size_t i=0;i<used.size();++i)
            if (!used[i]) out->propTextures[i].reset();
        return out;
    }

    // Authored cloth pieces (ModelFileData.clothData) -> CPU proxy meshes for the
    // file-driven cloth sim. Each carries its own low-res mesh + constraints + pins.
    for (const auto& cp : model.clothPieces) {
        if (cp.verts.empty() || cp.edges.empty()) continue;
        ClothPieceCPU d;
        d.materialIndex = cp.materialIndex;
        d.lockCount = cp.lockCount;
        d.gravity = cp.gravity; d.drag = cp.drag; d.wind = cp.wind;
        d.rigidness = cp.rigidness; d.translateWeight = cp.translateWeight;
        d.vertices.reserve(cp.verts.size());
        for (const auto& v : cp.verts) {
            GVertex g{v.px, v.py, v.pz, v.nx, v.ny, v.nz, v.tx, v.ty, v.tz, v.bx, v.by, v.bz, v.u, v.v};
            g.rgba = v.rgba;
            for (int c = 0; c < 7; ++c) { g.uv1[c][0] = v.uv[c][0]; g.uv1[c][1] = v.uv[c][1]; }
            d.vertices.push_back(g);
        }
        d.indices = cp.indices;
        d.edges.reserve(cp.edges.size());
        for (const auto& e : cp.edges) d.edges.push_back({e.a, e.b, e.relationship, e.restLength});
        out->clothPieces.push_back(std::move(d));
    }

    // Skeleton (bind pose) + embedded-animation metadata. `skel` is the inline rig,
    // or the external rig resolved up front (see the fileReference block above).
    out->skeletonVersion = skel->fileVersion;
    out->skeletonType = skel->skelDataType;
    out->externalSkeletonRef = model.skeleton.externalRef;
    out->joints.reserve(skel->bones.size());
    for (const auto& b : skel->bones) {
        ModelJoint j;
        j.pos[0] = b.worldPos[0]; j.pos[1] = b.worldPos[1]; j.pos[2] = b.worldPos[2];
        j.parent = b.parent;
        j.name = b.name;
        for (int k = 0; k < 3; ++k) j.localPos[k] = b.localPos[k];
        for (int k = 0; k < 4; ++k) j.localQuat[k] = b.localQuat[k];
        for (int k = 0; k < 9; ++k) j.localScale[k] = b.scaleShear[k];
        for (int k = 0; k < 16; ++k) j.invWorld[k] = b.invWorld[k];
        out->joints.push_back(std::move(j));
    }
    out->hasAnimation = model.anim.present || !model.anim.imports.empty();
    out->animationVersion = model.anim.present ? static_cast<int>(model.anim.chunkVersion) : -1;
    out->animationType = model.anim.typeKey;
    out->animationModelRef = model.anim.modelReference;
    for (const auto& imp : model.anim.imports) out->animationImports.push_back(imp.fileId);

    // Pull in the external animation banks before decoding. A geometry MODL
    // usually carries one static "zeropose" and names the files holding its real
    // locomotion in ModelFileAnimationBank.imports; without this the model looks
    // rigged but has nothing to play. Same shape as the external-rig resolution
    // above, one level over: reference by fileId, followed through the DAT.
    // Cheap when there is nothing to do -- the call returns immediately on an
    // empty import list.
    castlemist::model::resolveAnimImports(model, tpl, [&](uint32_t fileId) {
        return load_modl_bytes_by_fileid(dat, fileId);
    });

    out->visibility.rest = model.restVisibility();
    out->soundScript = model.soundScript ? model.soundScript : extRig.soundScript;
    if (!props && out->soundScript)
        out->soundFiles = model_sound_files(dat, out->soundScript, tpl);
    for (const auto& c : model.anim.clips) {
        out->animationTokens.push_back(c.token);
        if (!c.rawGranny.empty()) {
            castlemist::granny::Anim clip = castlemist::granny::parse(c.rawGranny.data(), c.rawGranny.size(), c.ptrSize);
            if (clip.valid) {
                out->animClips.push_back(std::move(clip));
                out->visibility.clips.push_back(c.visibility);
                out->animClipBank.push_back(c.bankFileId);
            }
        }
    }

    copy_effects(model.effects, *skel, *out);

    return out;
}

// Convenience overload for the single-model preview path, which (by design,
// see decompress_raw_entry) has no shared Gw2Dat to reuse -- it opens its own
// short-lived one. Fine when called once; NEVER call this in a loop over many
// models (that's exactly the per-model MFT re-parse this file used to do).
std::shared_ptr<ModelPreview> build_model_preview(const std::vector<uint8_t>& modl_bytes, const std::string& dat_path,
                                                   const nlohmann::json& tpl, bool want_game, uint32_t base_id) {
    Gw2Dat dat;
    try {
        load_dat_file(dat, dat_path);
    } catch (const std::exception&) {
        // Leave `dat` at its empty default state: get_by_base_id/decode_texture_by_fileid
        // simply fail to resolve any texture against empty tables, so the model still
        // builds (untextured) instead of the whole preview failing.
    }
    return build_model_preview(modl_bytes, dat, tpl, want_game, base_id);
}

// Decompress a MODL entry addressed by fileId (mirrors decode_texture_by_fileid
// but returns the raw decompressed packfile bytes).
std::vector<uint8_t> load_modl_bytes_by_fileid(Gw2Dat& dat, uint32_t fileId) {
    uint32_t base = get_by_base_id(dat, fileId);
    if (base == 0 || base - 1 >= dat.mft_data_list.size()) return {};
    const MftData& e = dat.mft_data_list[base - 1];
    try {
        std::vector<uint8_t> raw = read_entry_bytes(dat.file_info.file_path, e);
        if (e.compression_flag != 0 && raw.size() < 12) return {};
        return castlemist::cmp::decode_archive_bytes(raw, e.compression_flag != 0);
    } catch (const std::exception&) {
        return {};
    }
}

} // namespace castlemist::extract
