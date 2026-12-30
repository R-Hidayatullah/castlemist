#include "asset_layout.h"

#include <nlohmann/json.hpp>

namespace castlemist::extract::asset {
namespace {

// Only used when the dump lacks the exact mapping and the handler knows
// this version. Keep enough fields for a complete array stride, even for
// values the preview never displays. No offsets are shared across versions.
std::vector<Field> builtin(Name type) {
    if (type == "hvkC") return {{"bounds","float3",{},2}, {"flags","dword"}, {"water","float"},
        {"collisions","array_ptr","Mesh"}, {"blockers","array_ptr","Fence"}, {"animations","array_ptr","State"}};
    if (type == "Mesh") return {{"indices","array_ptr","word"}, {"vertices","array_ptr","float3"},
        {"surfaces","array_ptr","word"}, {"mopp","array_ptr","byte"}};
    if (type == "Fence") return {{"vertices","array_ptr","float3"}};
    if (type == "State") return {{"sequence","qword"}, {"collisionIndices","array_ptr","dword"},
        {"blockerIndices","array_ptr","dword"}};
    if (type == "mpsd") return {{"shadowDims","dword2"}, {"tileDims","dword2"}, {"tiles","array_ptr","Tile"},
        {"transform","array","float",22}, {"shadowEye","float3"}, {"shadowDir","float3"}};
    if (type == "Tile") return {{"compressionMode","dword"}, {"bytes","array_ptr","byte"}};
    if (type == "mMet") return {{"maps","array_ptr","Map"}};
    if (type == "Map") return {{"mapId","word"}, {"mapType","byte"}};
    if (type == "cmaC") return {{"files","array_ptr","File"}};
    if (type == "File") return {{"modelFileStr","wchar_ptr"}, {"modelFile","fileref"}, {"collisionFile","fileref"},
        {"scales","array_ptr","float"}};
    if (type == "prlt") return {{"mapArray","array_ptr","PortalMap"}};
    if (type == "PortalMap") return {{"mapGUID","byte16"}, {"mapRedirectorArray","array_ptr","Exit"},
        {"mapStartArray","array_ptr","Start"}};
    if (type == "Exit") return {{"mapGUID","byte16"}, {"token","dword"}, {"position","float3"}, {"radius","float"}};
    if (type == "Start") return {{"token","dword"}, {"modelArray","array_ptr","Model"},
        {"position","float3"}, {"radius","float"}};
    if (type == "Model") return {{"filename","filename"}, {"flags","dword"}, {"type","dword"}, {"permutation","qword"}};
    // AMSP v33, 64-bit. Include trailing fields in the two array strides.
    if (type == "AMSP") return {{"cues","qword",{},3}, {"settings","ptr"}, {"handler","array_ptr","Handler"},
        {"metaSound","array_ptr","MetaSound"}, {"scriptRef","array_ptr","ScriptRef"},
        {"triggerKey","array_ptr","TriggerKey"}, {"property","array_ptr","SoundProperty"}};
    if (type == "Handler") return {{"name","qword"}, {"flags","dword"}, {"byteCode","array_ptr","byte"}};
    if (type == "TriggerKey") return {{"name","qword"}, {"triggerMarker","array_ptr","TriggerMarker"}};
    if (type == "TriggerMarker") return {{"cue","qword"}, {"end","qword"}, {"time","float"}, {"type","byte"}};
    if (type == "SoundProperty") return {{"name","qword"}, {"tokenValue","qword"}, {"floatValue","float"}};
    if (type == "MetaSound") return {{"category","qword"}, {"endCue","qword"}, {"name","qword"},
        {"other","qword",{},2}, {"dsp","array_ptr"}, {"attenuation","ptr"},
        {"fileName","array_ptr","SoundFile"}, {"parameters","byte",{},254}};
    if (type == "SoundFile") return {{"condition","qword"}, {"language","qword"}, {"volume","float"},
        {"weight","float"}, {"fileName","filename"}, {"flags","byte4"}};
    if (type == "ScriptRef") return {{"name","qword"}, {"fileName","filename"}};
    if (type == "emoc") return {{"Animation","array_ptr","Emote"}};
    if (type == "Emote") return {{"Token","qword"}, {"Timing","array_ptr","Timing"}};
    if (type == "Timing") return {{"ModelFile","fileref"}, {"BlendIn","float"}, {"BlendOut","float"},
        {"IntroDuration","dword"}, {"LoopDuration","dword"}, {"OutroDuration","dword"}, {"StartOffset","dword"}};
    if (type == "anic") return {{"sequences","array_ptr","Sequence"}};
    if (type == "mach") return {{"machines","array_ptr","Machine"}, {"models","array_ptr","MachineModel"}};
    if (type == "Machine") return {{"states","array_ptr"}};
    if (type == "MachineModel") return {{"modelFileId","fileref"}, {"modelFileRaw","wchar_ptr"},
        {"machineIndex","dword"}, {"listeners","byte16"}};
    if (type == "Scene") return {{"startingSequence","qword"}, {"sequence","array_ptr","Shot"}};
    if (type == "Shot") return {{"name","token64"}, {"playScript","token64"}, {"updateScript","token64"},
        {"environmentMap","filename"}, {"map","wchar_ptr"}, {"clientMap","wchar_ptr"},
        {"length","float"}, {"flags","dword"}, {"trackGroup","array_ptr","Group"}};
    if (type == "Group") return {{"name","token64"}, {"flags","dword"}, {"prop","array_ptr","Property"},
        {"track","array_ptr","Track"}, {"type","byte"}};
    if (type == "Property") return {{"value","qword"}, {"pathVal","filename"}, {"type","byte"}};
    if (type == "Track") return {{"name","qword"}, {"curveKey","array_ptr"}, {"flagKey","array_ptr"},
        {"triggerKey","array_ptr"}, {"type","byte"}};
    if (type == "fall") return {{"fallbacks","array_ptr","Fallback"}};
    if (type == "Fallback") return {{"sourceAnim","qword"}, {"targetAnims","array_ptr","qword"}};
    if (type == "GRMT") return {{"texArrayRange","byte"}, {"texCount","byte"}, {"sortOrder","byte"},
        {"sortTri","byte"}, {"procAnim","byte"}, {"debugFlags","dword"}, {"flags","dword"},
        {"texTokens","array_ptr","token64"}};
    if (type == "BGFX" || type == "BGFX3") return {{"shaders","array_ptr",type == "BGFX3" ? "Shader3" : "Shader"},
        {"samplers","array_ptr","Sampler"}, {"techniques","array_ptr","Technique"}};
    if (type == "Shader" || type == "Shader3") {
        Name binary = type == "Shader" ? "Binary" : "Binary3";
        return {{"isPixelShader","dword"}, {"dx11Shader","struct",binary}, {"other","struct",binary}};
    }
    if (type == "Binary" || type == "Binary3") return {{"data","array_ptr","byte"},
        {"tables","array_ptr",{},type == "Binary" ? 2u : 3u}};
    if (type == "Sampler") return {{"state","dword"}};
    if (type == "Technique") return {{"quality","dword"}, {"passes","array_ptr","Pass"}};
    if (type == "Pass") return {{"effects","array_ptr","Effect"}};
    if (type == "Effect") return {{"token","qword"}, {"renderState","qword"}, {"shaderPassFlags","dword"},
        {"pixelShaderIndex","dword"}, {"vertexShaderVariants","array_ptr","VertexVariant"}};
    if (type == "VertexVariant") return {{"variant","dword"}, {"vertexShaderIndex","dword"}};
    if (type == "Sequence") return {{"sequence","qword"}, {"animationData","array_ptr","Variant"}};
    if (type == "Variant") return {{"token","token64"}, {"flags","dword"}, {"blendInTime","float"},
        {"blendOutTime","float"}, {"chargeStages","array_ptr","Stage"}, {"steps","array_ptr","Step"},
        {"triggers","array_ptr","Trigger"}};
    if (type == "Stage") return {{"duration","word"}, {"level","byte"}};
    if (type == "Trigger") return {{"trigger","byte"}, {"time","dword"}, {"flags","dword"}};
    if (type == "Step") return {{"type","byte"}, {"animationSpeed","float"}, {"flags","dword"},
        {"action","ptr","Action"}, {"move","ptr","Action"}};
    if (type == "Action") return {{"duration","dword"}};
    if (type == "MODL") return {{"bank","ptr","Bank"}, {"anim","struct","Clip"}};
    if (type == "Clip") return {{"animation","array_ptr","byte"}, {"pointers","array_ptr","dword"}};
    if (type == "Bank") return {{"animations","ptr_array_ptr","Animation"}, {"compoundAnimations","array_ptr","Compound"},
        {"fallbacks","array_ptr","token64"}, {"imports","array_ptr","Import"}};
    if (type == "AFNT") return {{"fonts","array_ptr","Font"}};
    if (type == "Font") return {{"header","array","byte",14}, {"width","byte"}, {"height","byte"},
        {"glyphs","array","filename",13}};
    throw InvalidLayout{};
}

Name string(const nlohmann::json& value) {
    return value.get_ref<const std::string&>();
}

std::vector<Field> load_fields(const nlohmann::json& doc, Name type) {
    const auto& fields = doc.at("types").at(type).at("fields");
    if (!fields.is_array()) throw InvalidLayout{};
    std::vector<Field> result;
    result.reserve(fields.size());
    for (const auto& entry : fields) {
        Field f{string(entry.at("name")), string(entry.at("kind"))};
        if (f.kind == "struct") {
            f.element = string(entry.at("type"));
        } else if (f.kind == "array" || f.kind == "array_ptr" || f.kind == "ptr_array_ptr" || f.kind == "ptr") {
            const auto& element = entry.at(f.kind == "ptr" ? "target" : "element");
            f.element = string(element.is_object() ? element.at("struct") : element);
            if (f.kind == "array") {
                const auto& count = entry.at("count");
                if (!count.is_number_integer()) throw InvalidLayout{};
                f.count = count.get<size_t>();
            }
        }
        result.push_back(f);
    }
    return result;
}

} // namespace

const Field* Layout::find(Name name) const {
    for (const auto& f : fields)
        if (f.name == name) return &f;
    return nullptr;
}

Chunk::Chunk(const std::vector<uint8_t>& data, int width, const core::PackfileChunk& c,
             const nlohmann::json* doc)
    : PackfileReader(data, width), root(c.root), end(c.end), doc_(doc) {
    if (c.offset < 12 || root < c.offset + 12 || end < root || end > data.size()) throw InvalidChunk{};
}

void Chunk::require(size_t pos, size_t length) const {
    if (pos < root || pos > end || length > end - pos) throw InvalidChunk{};
}

size_t Chunk::pointer(size_t pos, size_t length) const {
    require(pos, pointer_size());
    if (!sptr(pos)) return 0;
    const size_t target = deref(pos);
    require(target, length);
    return target;
}

uint32_t Chunk::file(size_t field) const {
    return pointer(field, 4) ? fileref(field) : 0;
}

size_t Chunk::width(Name k) const {
    if (k == "ptr" || k == "filename" || k == "fileref" || k == "wchar_ptr" || k == "char_ptr")
        return pointer_size();
    if (k == "array_ptr" || k == "ptr_array_ptr" || k == "variant") return array_ptr_size();
    if (k == "byte") return 1;
    if (k == "word") return 2;
    if (k == "byte3") return 3;
    if (k == "byte4" || k == "dword" || k == "float" || k == "token32") return 4;
    if (k == "word3") return 6;
    if (k == "dword2" || k == "qword" || k == "float2" || k == "double" || k == "token64") return 8;
    if (k == "float3") return 12;
    if (k == "byte16" || k == "dword4" || k == "float4") return 16;
    return 0;
}

const Layout& Chunk::layout(Name type, size_t depth) const {
    // Cache per chunk, never across different template snapshots or PF widths.
    // A zero size in the cache marks an unfinished (recursive by-value) type.
    if (depth > 64 || type.empty()) throw InvalidLayout{};
    auto [it, inserted] = layouts_.try_emplace(type);
    auto& result = it->second;
    if (inserted) {
        result.fields = doc_ ? load_fields(*doc_, type) : builtin(type);
        size_t total = 0;
        for (auto& f : result.fields) {
            size_t stride = width(f.kind);
            if (f.kind == "struct") stride = layout(f.element, depth + 1).size;
            if (f.kind == "array") {
                stride = width(f.element);
                if (!stride) stride = layout(f.element, depth + 1).size;
            }
            if (!stride || !f.count || f.count > (UINT32_MAX - total) / stride) throw InvalidLayout{};
            f.offset = total;
            f.size = f.count * stride;
            total += f.size;
        }
        result.size = total;
    }
    if (!result.size) throw InvalidLayout{};
    return result;
}

const Field& Record::field(Name name, Name kind) const {
    const auto* f = layout.find(name);
    if (!f || (!kind.empty() && kind != f->kind)) throw InvalidLayout{};
    chunk.require(pos + f->offset, f->size);
    return *f;
}

size_t Record::address(Name name, Name kind) const { return pos + field(name, kind).offset; }

uint32_t Record::number(Name name) const {
    const auto& f = field(name, {});
    if (f.kind == "byte") return chunk.u8(pos + f.offset);
    if (f.kind == "word") return chunk.u16(pos + f.offset);
    if (f.kind == "dword" || f.kind == "token32") return chunk.u32(pos + f.offset);
    throw InvalidLayout{};
}

uint64_t Record::token(Name name) const {
    const auto& f = field(name, {});
    if (f.kind != "qword" && f.kind != "token64") throw InvalidLayout{};
    return chunk.bytes().u64(pos + f.offset);
}

uint32_t Record::file(Name name) const {
    const auto& f = field(name, {});
    if (f.kind != "filename" && f.kind != "fileref") throw InvalidLayout{};
    return chunk.file(pos + f.offset);
}

Record Record::nested(Name name) const {
    const auto& f = field(name, {});
    if (f.kind != "struct" && f.kind != "ptr") throw InvalidLayout{};
    const auto& inner = chunk.layout(f.element);
    const size_t start = f.kind == "ptr" ? chunk.pointer(pos + f.offset, inner.size) : pos + f.offset;
    return {chunk, inner, start};
}

Rows Record::rows(Name name, Name scalar) const {
    const auto& f = field(name, {});
    const auto at = pos + f.offset;
    Rows rows;
    rows.chunk = &chunk;
    if (f.kind == "ptr_array_ptr" && scalar == "ptr") {
        rows.stride = chunk.pointer_size();
    } else if (f.kind == "array_ptr") {
        if (scalar.empty()) {
            rows.layout = &chunk.layout(f.element);
            rows.stride = rows.layout->size;
        } else {
            if (f.element != scalar) throw InvalidLayout{};
            rows.stride = chunk.width(scalar);
        }
    } else throw InvalidLayout{};
    if (!rows.stride) throw InvalidLayout{};
    rows.count = chunk.u32(at);
    if (rows.count) {
        rows.first = chunk.pointer(at + 4, 1);
        if (!rows.first || rows.count > (chunk.end - rows.first) / rows.stride) throw InvalidChunk{};
    }
    return rows;
}

Record Rows::record(size_t i) const {
    if (!layout || i >= count) throw InvalidChunk{};
    return {*chunk, *layout, (*this)[i]};
}

} // namespace castlemist::extract::asset
