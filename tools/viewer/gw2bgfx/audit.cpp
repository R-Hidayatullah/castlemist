/// Read-only archive audit. Emit a row for every model, bank and AMAT, even
/// when one record fails. This checks decode and linkage, not GPU output.
#include "amat_load.h"
#include "castlemist/core/packfile.h"
#include "castlemist/native/cmp_decompress_method0.hpp"
#include "castlemist/native/gw2dat.h"
#include <sqlite3.h>

#include <atomic>
#include <fstream>
#include <iostream>
#include <memory>
#include <thread>

namespace {
using namespace castlemist;
using namespace gw2bgfx;

struct Row {
    uint32_t base = 0;
    bool shader = false;
    int modl = -1, anim = -1, bgfxVersion = -1;
    unsigned clips = 0, badClips = 0, constants = 0, uv = 0, clouds = 0, missingCurves = 0;
    unsigned materials = 0, missingShaders = 0, imports = 0, missingBanks = 0, emitters = 0;
    unsigned programs = 0, badPrograms = 0;
    unsigned unmatchedClouds = 0, meshEmitters = 0, missingUV = 0, missingConstants = 0;
    std::string error;
};

std::vector<Row> indexed(const char* path, const Gw2Dat& dat) {
    sqlite3* connection = nullptr;
    int rc = sqlite3_open_v2(path, &connection, SQLITE_OPEN_READONLY, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(connection, sqlite3_close);
    if (rc != SQLITE_OK) throw std::runtime_error("cannot open index");
    sqlite3_stmt* query = nullptr;
    const char* sql = "SELECT base_id,container,offset,size FROM entries "
                      "WHERE container IN ('MODL','AMAT') ORDER BY container,offset";
    if (sqlite3_prepare_v2(connection, sql, -1, &query, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(connection));
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(query, sqlite3_finalize);
    std::vector<Row> rows;
    while ((rc = sqlite3_step(query)) == SQLITE_ROW) {
        auto& row = rows.emplace_back();
        row.base = uint32_t(sqlite3_column_int64(query, 0));
        row.shader = *sqlite3_column_text(query, 1) == 'A';
        const auto& entry = dat.mft_data_list.at(row.base - 1);
        if (entry.offset != uint64_t(sqlite3_column_int64(query, 2)) ||
            entry.size != uint32_t(sqlite3_column_int64(query, 3)))
            throw std::runtime_error("archive/index mismatch at " + std::to_string(row.base));
    }
    if (rc != SQLITE_DONE || rows.empty()) throw std::runtime_error("index query failed or empty");
    return rows;
}

void checkPackage(model::Extractor& reader, Row& row) {
    const auto pkg = convertAmat(reader.extractAmatTree());
    if (!pkg.ok()) throw std::runtime_error(pkg.error);
    const int tier = amatSelectTechnique(pkg, 4);
    const auto cpu = reader.extractAmat();
    for (uint32_t variant : {0u, 1u, 2u}) {
        auto sel = amatSelectEffect(pkg, tier, 0, model::kAmatOpaqueEffectToken, variant);
        ++row.programs;
        auto valid = [&](uint32_t index, char kind) {
            const auto& binary = pkg.shaders.at(index).dx11Shader;
            const auto info = inspectBgfxBlob(binary.data);
            if (!info.valid || info.kind != kind || info.version != 11) return false;
            const auto uniforms = parseBgfxBlobUniforms(binary.data);
            if (uniforms.size() != info.uniformCount) return false;
            size_t count = 0;
            for (const auto& u : uniforms) {
                if (!u.isSampler()) { ++count; continue; }
                if (std::none_of(binary.samplers.begin(), binary.samplers.end(), [&](const auto& s) {
                    return s.textureIndex != UINT32_MAX && s.textureSlot == u.regIndex;
                })) return false;
            }
            return count == binary.constants.size();
        };
        if (!sel.ok || !valid(sel.vertexShaderIndex, 'V') || !valid(sel.pixelShaderIndex, 'F') ||
            (variant == 0 && (cpu.vsIndex != int(sel.vertexShaderIndex) || cpu.psIndex != int(sel.pixelShaderIndex)
                             || cpu.passFlags != sel.effect->shaderPassFlags || cpu.renderState != sel.effect->renderState)))
            ++row.badPrograms;
    }
}

void checkModel(model::Extractor& reader, Row& row, Gw2Dat& dat, const std::vector<char>& kinds) {
    const auto m = reader.extract();
    auto resolves = [&](uint32_t file, char kind) {
        auto base = get_by_base_id(dat, file);
        return base && base < kinds.size() && kinds[base] == kind;
    };
    for (const auto& mat : m.materials) {
        ++row.materials;
        if (!resolves(mat.materialFile, 'A')) ++row.missingShaders;
    }
    for (const auto& bank : m.anim.imports) {
        ++row.imports;
        if (!resolves(bank.fileId, 'M')) ++row.missingBanks;
    }
    row.emitters = unsigned(m.effects.emitters.size());
    for (const auto& e : m.effects.emitters) if (e.hasMesh) ++row.meshEmitters;
    for (const auto& clip : m.anim.clips) {
        ++row.clips;
        const auto decoded = clip.decode();
        if (!decoded.valid) ++row.badClips;
        for (const auto& v : decoded.vectors) {
            using Kind = granny::VectorBinding::Kind;
            const auto& b = v.binding;
            if (b.kind == Kind::Cloud) {
                ++row.clouds;
                if (std::none_of(m.effects.emitters.begin(), m.effects.emitters.end(),
                                 [&](const auto& e) { return e.bone == b.target; })) ++row.unmatchedClouds;
            } else if (b.kind == Kind::UV) {
                ++row.uv;
                if (std::none_of(m.materials.begin(), m.materials.end(), [&](const auto& mat) {
                    return std::any_of(mat.textures.begin(), mat.textures.end(),
                                      [&](const auto& t) { return t.uvAnimId == b.target; });
                })) ++row.missingUV;
            } else {
                ++row.constants;
                if (std::none_of(m.materials.begin(), m.materials.end(), [&](const auto& mat) {
                    return (b.kind == Kind::MaterialId ? mat.materialId : mat.index) == b.target;
                })) ++row.missingConstants;
            }
            if (v.binding.group != UINT32_MAX && v.binding.track != UINT32_MAX && v.curve.controls.empty())
                ++row.missingCurves;
        }
    }
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 4) {
        std::cerr << "Usage: gw2bgfx_audit Gw2.dat gw2_index.db gw2_packfile.json > audit.csv\n";
        return 2;
    }
    Gw2Dat dat;
    load_dat_file(dat, argv[1]);
    nlohmann::json tpl;
    std::ifstream(argv[3]) >> tpl;
    auto rows = indexed(argv[2], dat);
    std::vector<char> kinds(dat.mft_data_list.size() + 1);
    for (const auto& row : rows) kinds.at(row.base) = row.shader ? 'A' : 'M';
    std::atomic<size_t> next = 0;
    auto worker = [&] {
        std::ifstream archive(argv[1], std::ios::binary);
        for (;;) {
            const size_t i = next++;
            if (i >= rows.size()) break;
            if (i % 10000 == 0) std::cerr << i << " / " << rows.size() << '\n';
            auto& row = rows[i];
            try {
                const auto& ent = dat.mft_data_list.at(row.base - 1);
                std::vector<uint8_t> raw(ent.size);
                archive.clear();
                if (!archive.seekg(ent.offset).read(reinterpret_cast<char*>(raw.data()), ent.size))
                    throw std::runtime_error("archive read failed");
                auto data = cmp::decode_archive_payload_with_policy(raw, ent.extra_bytes());
                if (!core::is_packfile(data, row.shader ? "AMAT" : "MODL"))
                    throw std::runtime_error("wrong container");
                for (const auto& c : core::chunks(data)) {
                    const std::string_view name(c.name);
                    if (name == "MODL") row.modl = c.version;
                    if (name == "ANIM") row.anim = c.version;
                    if (name == "BGFX") row.bgfxVersion = c.version;
                    if ((name == "MODL" || name == "ANIM" || name == "BGFX") &&
                        schema::chunk_type(tpl, row.shader ? "AMAT" : "MODL", c.name,
                                           std::to_string(c.version)).empty())
                        throw std::runtime_error("missing schema");
                }
                model::Extractor reader(data, tpl);
                if (row.shader) checkPackage(reader, row);
                else checkModel(reader, row, dat, kinds);
            } catch (const std::exception& e) {
                row.error = e.what();
                for (char& ch : row.error) if (ch == ',' || ch == '\r' || ch == '\n') ch = ' ';
            }
        }
    };
    std::vector<std::jthread> workers;
    for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency(), 1u, 6u); ++i)
        workers.emplace_back(worker);
    workers.clear();
    std::cout << "base_id,file_id_1,file_id_2,modl,anim,bgfx,clips,bad_clips,constants,uv,cloud_tracks,missing_curves,"
                 "materials,missing_amat,imports,missing_bank,emitters,programs,bad_programs,"
                 "unmatched_cloud_tracks,mesh_emitters,unmatched_uv_tracks,unmatched_material_tracks,error\n";
    bool failed = false;
    for (const auto& r : rows) {
        // Match the archive browser's ascending file ID columns.
        const auto ids = get_by_file_id(dat, r.base);
        std::cout << r.base << ',';
        if (!ids.empty()) std::cout << ids[0];
        std::cout << ',';
        if (ids.size() > 1) std::cout << ids[1];
        std::cout << ',' << r.modl << ',' << r.anim << ',' << r.bgfxVersion << ','
                  << r.clips << ',' << r.badClips << ',' << r.constants << ',' << r.uv << ','
                  << r.clouds << ',' << r.missingCurves << ',' << r.materials << ',' << r.missingShaders
                  << ',' << r.imports << ',' << r.missingBanks << ',' << r.emitters << ','
                  << r.programs << ',' << r.badPrograms << ',' << r.unmatchedClouds << ',' << r.meshEmitters
                  << ',' << r.missingUV << ',' << r.missingConstants << ',' << r.error << '\n';
        failed |= !r.error.empty() || r.badClips || r.badPrograms || r.missingCurves ||
                  r.missingShaders || r.missingBanks;
    }
    return failed ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 2;
}
