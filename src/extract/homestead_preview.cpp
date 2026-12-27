#include "castlemist/extract/homestead_preview.h"
#include "castlemist/db/index_db.h"

#include <tinyxml2.h>

#include <charconv>
#include <fstream>
#include <sstream>
#include <string_view>

namespace castlemist::extract {
namespace {

constexpr size_t maxBytes = 16 * 1024 * 1024;
constexpr auto whitespace = " \t\r\n";

[[noreturn]] void invalid(const tinyxml2::XMLNode& node, const std::string& message) {
    throw std::runtime_error("Homestead XML line " + std::to_string(node.GetLineNum()) + ": " + message);
}

uint32_t unsignedAttribute(const tinyxml2::XMLElement& element, const char* name) {
    const char* value = element.Attribute(name);
    std::string_view text = value ? value : "";
    uint32_t number = 0;
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, number);
    if (result.ec != std::errc{} || result.ptr != end)
        invalid(element, std::string("invalid unsigned integer for ") + name);
    return number;
}

// Read exactly one or three whitespace-separated floats, independent of the
// desktop decimal separator. Reject overflow, non-finite values and suffixes.
void numbers(const tinyxml2::XMLElement& element, const char* name, float* values, int count) {
    const char* value = element.Attribute(name);
    std::string_view text = value ? value : "";
    for (int i = 0; i < count; ++i) {
        auto start = text.find_first_not_of(whitespace);
        if (start == text.npos) invalid(element, std::string("missing value in ") + name);
        text.remove_prefix(start);
        auto token = text.substr(0, text.find_first_of(whitespace));
        text.remove_prefix(token.size());
        if (token.starts_with('+') && !token.starts_with("+-")) token.remove_prefix(1);
        auto end = token.data() + token.size();
        auto result = std::from_chars(token.data(), end, values[i]);
        if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(values[i]))
            invalid(element, std::string("invalid value in ") + name);
    }
    if (text.find_first_not_of(whitespace) != text.npos)
        invalid(element, std::string("extra value in ") + name);
}

bool ignorable(const tinyxml2::XMLNode& node) {
    return node.ToComment() || (node.ToText() &&
        std::string_view(node.Value()).find_first_not_of(whitespace) == std::string_view::npos);
}

void resolve(HomesteadPreview& preview) {
    const auto assets = db::homestead_assets(preview.mapId);
    if (assets.maps.size() != 1)
        throw std::runtime_error("Expected one mapc for map ID " + std::to_string(preview.mapId) +
            ". Check the maps API import or gw2_names.db.");
    preview.mapFileId = assets.maps.front().fileId;
    preview.mapBaseId = assets.maps.front().baseId;
    for (auto& p : preview.placements) {
        auto it = assets.decorations.find(p.id);
        if (it == assets.decorations.end())
            throw std::runtime_error("No model for decoration " + std::to_string(p.id) +
                ". Update the homestead/decorations API import or gw2_names.db.");
        if (it->second.size() != 1)
            throw std::runtime_error("Ambiguous model for decoration " + std::to_string(p.id));
        p.fileId = it->second.front().fileId;
        p.baseId = it->second.front().baseId;
    }
}

} // namespace

HomesteadPreview parse_homestead_xml(const std::string& xml) {
    if (xml.size() > maxBytes || xml.find('\0') != xml.npos)
        throw std::runtime_error("Expected UTF-8 homestead XML up to 16 MiB");
    tinyxml2::XMLDocument doc;
    if (doc.Parse(xml.data(), xml.size()) != tinyxml2::XML_SUCCESS)
        throw std::runtime_error(std::string("Invalid homestead XML: ") + doc.ErrorStr());
    auto root = doc.RootElement();
    if (!root || std::string_view(root->Name()) != "Decorations" || !root->Attribute("version", "1"))
        throw std::runtime_error("Expected Decorations XML version 1");
    for (auto n = doc.FirstChild(); n; n = n->NextSibling())
        if (n != root && !n->ToDeclaration() && !ignorable(*n))
            invalid(*n, "unexpected document content or DTD");
    if (root->Attribute("type") && unsignedAttribute(*root, "type") != 0)
        invalid(*root, "only full-map layouts (type 0) are supported");
    HomesteadPreview out;
    out.mapId = unsignedAttribute(*root, "mapId");
    if (!out.mapId) invalid(*root, "expected a positive mapId");
    for (auto n = root->FirstChild(); n; n = n->NextSibling()) {
        if (ignorable(*n)) continue;
        auto prop = n->ToElement();
        if (!prop || std::string_view(prop->Name()) != "prop") invalid(*n, "expected a prop");
        if (out.placements.size() >= maxHomesteadPlacements) invalid(*n, "too many placements");
        HomesteadPlacement p;
        p.id = unsignedAttribute(*prop, "id");
        if (!p.id) invalid(*prop, "expected a positive decoration ID");
        numbers(*prop, "pos", p.instance.pos, 3);
        numbers(*prop, "rot", p.instance.rot, 3);
        if (prop->Attribute("scl")) numbers(*prop, "scl", &p.instance.scale, 1);
        if (p.instance.scale <= 0) invalid(*prop, "scale must be positive");
        for (auto child = prop->FirstChild(); child; child = child->NextSibling()) {
            if (ignorable(*child)) continue;
            if (p.payload || !child->ToElement() || std::string_view(child->Value()) != "payload")
                invalid(*child, "unexpected prop content");
            p.payload = true; // Text and mannequin data are opaque to the renderer.
        }
        out.placements.push_back(p);
    }
    return out;
}

HomesteadPreview load_homestead_preview(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input || input.tellg() < 0) throw std::runtime_error("Cannot open homestead template");
    const auto size = static_cast<size_t>(input.tellg());
    if (size > maxBytes) throw std::runtime_error("Homestead preview exceeds 16 MiB");
    std::string bytes(size, '\0');
    if (!input.seekg(0).read(bytes.data(), size)) throw std::runtime_error("Cannot read homestead template");
    const auto start = bytes.find_first_not_of(whitespace);
    if (start != bytes.npos && std::string_view(bytes).substr(start).starts_with("CMHOMESTEAD1")) {
        std::istringstream in(bytes);
        return read_homestead_preview(in);
    }
    auto preview = parse_homestead_xml(bytes);
    resolve(preview);
    return preview;
}

} // namespace castlemist::extract
