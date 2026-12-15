/// @file
/// @brief Tests for the native struct template generator, on synthetic PE images.

#include "test_framework.h"

#include "castlemist/format/struct_template.h"
#include "castlemist/format/template_generator.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <nlohmann/json.hpp>
#include <string_view>
#include <thread>
#include <windows.h>

namespace {

namespace fs = std::filesystem;
using namespace castlemist::format;
using Json = nlohmann::json;

constexpr uint64_t kBase = 0x140000000;
constexpr uint64_t kRdata = kBase + 0x23000;
constexpr uint64_t kData = kBase + 0x35000;
constexpr size_t kRdataRaw = 0x200;
constexpr size_t kDataRaw = 0xa00;
constexpr uint32_t kTimestamp = 1234567890;
constexpr size_t kNt = 0x80;
constexpr size_t kOpt = kNt + 24;
constexpr size_t kSections = kOpt + 0xf0;
constexpr size_t kTab = 0x140;
constexpr size_t kOtherTab = 0x1b0;

struct Image {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(0xe00);
    size_t data_raw = kDataRaw;

    Image() {
        write(0, "MZ");
        put(0x3c, kNt, 4);
        write(kNt, "PE");
        put(kNt + 4, 0x8664, 2);
        put(kNt + 6, 2, 2);
        put(kNt + 8, kTimestamp, 4);
        put(kNt + 20, 0xf0, 2);
        put(kOpt, 0x20b, 2);
        put(kOpt + 24, kBase, 8);
        put(kOpt + 32, 0x1000, 4);
        put(kOpt + 36, 0x200, 4);
        put(kOpt + 56, 0x40000, 4);   // SizeOfImage: room for an enlarged .data
        put(kOpt + 60, 0x200, 4);
        section(kSections, ".rdata", kRdata, 0x7a0, kRdataRaw, 0x800);
        section(kSections + 40, ".data", kData, 0x800, kDataRaw, 0x400);

        chunk(0x20, "TEST", 3, kRdata + kTab);
        chunk(0x30, "SHAR", 3, kRdata + kTab);
        chunk(0x40, "tri", 1, kRdata + kOtherTab);
        chunk(0x50, "INV!", 1, kRdata + kOtherTab);
        chunk(0x80, "NEXT", 1, kRdata + kOtherTab);
        chunk(0x90, "SHAR", 1, kRdata + kOtherTab);
        chunk(0xa0, "tri", 1, kRdata + kOtherTab);
        chunk(0xc0, "TEST", 3, kRdata + kTab);
        chunk(0xd0, "MORE", 1, kRdata + kOtherTab);
        put(kRdataRaw + kTab, kData, 8);
        put(kRdataRaw + kTab + 48, kData + 0x100, 8);
        put(kRdataRaw + kOtherTab, kData + 0x100, 8);

        write(kRdataRaw + 0x300, "Fixture");
        write(kRdataRaw + 0x310, "values");
        write(kRdataRaw + 0x320, "nested");
        write(kRdataRaw + 0x330, "choice");
        write(kRdataRaw + 0x340, "byte");
        field(0x00, 0x01, kRdata + 0x310, kData + 0x200, 4);
        field(0x20, 0x14, kRdata + 0x320, kData + 0x100);
        field(0x40, 0x1c, kRdata + 0x330, kData + 0x220, 1);
        field(0x60, 0, kRdata + 0x300);
        field(0x100, 0x05, kRdata + 0x340);
        field(0x120, 0, kRdata + 0x300);
        field(0x200, 0x0a, 0);  // an unnamed primitive wrapper
        put(kDataRaw + 0x220, kData + 0x100, 8);
    }

    // Moves .data's file bytes to @p raw (past .rdata's), so that .rdata can grow.
    void move_data(size_t raw) {
        bytes.resize(std::max(bytes.size(), raw + 0x400));
        std::memmove(bytes.data() + raw, bytes.data() + data_raw, 0x400);
        std::memset(bytes.data() + data_raw, 0, std::min<size_t>(0x400, raw - data_raw));
        section(kSections + 40, ".data", kData, 0x800, raw, 0x400);
        data_raw = raw;
    }

    void write(size_t offset, std::string_view s) {
        std::memcpy(bytes.data() + offset, s.data(), s.size());
    }

    void put(size_t offset, uint64_t value, size_t width) {
        for (size_t i = 0; i < width; ++i) bytes[offset + i] = (value >> (i * 8)) & 0xff;
    }

    void section(size_t off, std::string_view name, uint64_t va, uint32_t virtual_size,
                 size_t raw, size_t raw_size) {
        write(off, name);
        put(off + 8, virtual_size, 4);
        put(off + 12, va - kBase, 4);
        put(off + 16, raw_size, 4);
        put(off + 20, raw, 4);
    }

    void chunk(size_t off, std::string_view name, uint32_t nver, uint64_t tab) {
        write(kRdataRaw + off, name);
        put(kRdataRaw + off + 4, nver, 4);
        put(kRdataRaw + off + 8, tab, 8);
    }

    void field(size_t off, uint16_t kind, uint64_t name, uint64_t child = 0, uint64_t count = 0) {
        put(data_raw + off, kind, 2);
        put(data_raw + off + 8, name, 8);
        put(data_raw + off + 16, child, 8);
        put(data_raw + off + 24, count, 8);
    }
};

struct Files {
    fs::path dir = fs::temp_directory_path() /
        ("cm-template-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path exe = dir / L"Gw2-64.exe";
    fs::path out = dir / L"gw2_packfile.json";

    Files() { CHECK(fs::create_directory(dir)); }
    ~Files() {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }

    void write(const Image& image) const {
        std::ofstream f(exe, std::ios::binary);
        f.write(reinterpret_cast<const char*>(image.bytes.data()), image.bytes.size());
        f.close();
        CHECK(f.good());
    }
};

TemplateGenResult generate_image(const Image& image, const TemplateGenOptions& options = {}) {
    Files files;
    files.write(image);
    return generate_struct_template(files.exe, options);
}

} // namespace

CM_TEST(template_generator, reads_tables_and_types) {
    Files files;
    files.write(Image{});
    std::vector<float> progress;
    const auto r = generate_struct_template_file(files.exe, files.out,
        {.progress = [&](float p) { progress.push_back(p); }});
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    CHECK_EQ(r.pe_timestamp, kTimestamp);
    CHECK_EQ(r.exe_size, 0xe00u);
    CHECK_EQ(r.chunk_count, 4u);
    CHECK_EQ(r.type_count, 2u);
    CHECK(!progress.empty());
    CHECK(std::is_sorted(progress.begin(), progress.end()));
    CHECK(progress.front() >= 0.0f);
    CHECK_NEAR(progress.back(), 1.0f, 0.0001f);

    std::ifstream in(files.out, std::ios::binary);
    const auto j = Json::parse(in);
    CHECK(j == Json::parse(r.json));
    CHECK_EQ(j.at("format").get<std::string>(), "gw2packfile");
    CHECK_EQ(j.at("pointerSize").get<int>(), 64);
    CHECK_EQ(j.at("source").at("exe").get<std::string>(), "Gw2-64.exe");
    CHECK_EQ(j.at("source").at("tool").get<std::string>(), "castlemist");
    CHECK_EQ(j.at("source").at("peTimestamp").get<uint32_t>(), kTimestamp);
    CHECK_EQ(j.at("source").at("size").get<uint64_t>(), 0xe00u);

    CHECK_EQ(j.at("fileTypes").size(), 2u);
    const auto& test = j.at("fileTypes").at("TEST");
    CHECK(test.at("TEST") == (Json{{"0", "Fixture"}, {"2", "Fixture_35100"}}));
    CHECK(test.at("tri") == (Json{{"0", "Fixture_35100"}}));
    CHECK(test.at("MORE") == test.at("tri"));
    CHECK(!test.contains("INV!"));
    CHECK(j.at("fileTypes").at("NEXT").at("SHAR") == test.at("tri"));
    CHECK(!j.at("chunks").contains("SHAR"));
    CHECK(j.at("chunks").at("TEST") == test.at("TEST"));

    const auto& tables = j.at("strucTabs").at("SHAR");
    CHECK(tables == Json::array({
        {{"tab", "0x140023140"}, {"nver", 3}, {"usedBy", {"TEST"}}, {"versions", test.at("TEST")}},
        {{"tab", "0x1400231B0"}, {"nver", 1}, {"usedBy", {"NEXT"}}, {"versions", test.at("tri")}}
    }));
    CHECK(j.at("strucTabs").at("tri").at(0).at("usedBy") == Json::array({"NEXT", "TEST"}));

    const auto& fields = j.at("types").at("Fixture").at("fields");
    CHECK(fields == Json::array({
        {{"name", "values"}, {"kind", "array"}, {"element", "dword"}, {"count", 4}},
        {{"name", "nested"}, {"kind", "struct"}, {"type", "Fixture_35100"}},
        {{"name", "choice"}, {"kind", "variant"}, {"alternatives", {"Fixture_35100"}}}
    }));
}

CM_TEST(template_generator, falls_back_to_text_and_uses_virtual_boundary) {
    Image image;
    image.write(kSections, std::string_view(".text\0", 6));
    // The script stops strictly before the last possible record in the mapped section.
    image.chunk(0x790, "ENDD", 1, kRdata + kOtherTab);
    image.chunk(0x7b0, "PAD", 1, kRdata + kOtherTab);
    // An overlapping-looking record on the wrong alignment is ignored.
    image.chunk(0xe1, "ODD", 1, kRdata + kOtherTab);
    const auto r = generate_image(image);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    const auto j = Json::parse(r.json);
    CHECK_EQ(j.at("fileTypes").size(), 2u);
    CHECK_EQ(j.at("chunks").size(), 4u);
}

CM_TEST(template_generator, rejects_non_pe_and_pe32) {
    Image image;
    image.write(0, "NO");
    auto r = generate_image(image);
    CHECK(!r.ok);
    CHECK(r.error.find("DOS header") != std::string::npos);
    image.write(0, "MZ");
    image.put(kOpt, 0x10b, 2);
    r = generate_image(image);
    CHECK(!r.ok);
    CHECK(r.error.find("PE32+") != std::string::npos);
}

CM_TEST(template_generator, rejects_truncated_image) {
    Image image;
    image.bytes.resize(kSections + 10);
    auto r = generate_image(image);
    CHECK(!r.ok);
    CHECK(!r.error.empty());
    image = Image{};
    image.bytes.pop_back();
    r = generate_image(image);
    CHECK(!r.ok);
    CHECK(r.error.find("truncated") != std::string::npos);
}

CM_TEST(template_generator, rejects_unmapped_reflection_pointers) {
    Image image;
    image.put(kRdataRaw + kTab, kData + 0x400, 8); // within the virtual zero-fill
    image.put(kRdataRaw + kOtherTab, kBase + 0x32000, 8); // RVA gap
    auto r = generate_image(image);
    CHECK(!r.ok);
    CHECK(r.error.find("No chunk_info") != std::string::npos);

    // Fixture.nested points nowhere: the three records of kTab are dropped, with what they
    // registered, and kOtherTab's records stand alone.
    image = Image{};
    image.field(0x20, 0x14, kRdata + 0x320, std::numeric_limits<uint64_t>::max());
    r = generate_image(image);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    CHECK_EQ(r.warnings.size(), 3u);
    CHECK(r.warnings.at(0).find("TEST at 0x140023020 (table 0x140023140)") != std::string::npos);
    CHECK(r.warnings.at(1).find("SHAR at 0x140023030") != std::string::npos);
    CHECK(r.warnings.at(2).find("TEST at 0x1400230C0") != std::string::npos);
    CHECK(r.warnings.at(0).find("outside") != std::string::npos);
    const auto j = Json::parse(r.json);
    // No trace of the dropped walk: Fixture_35100 is plain Fixture now.
    CHECK(j.at("types") == (Json{{"Fixture", {{"fields", {{{"name", "byte"}, {"kind", "byte"}}}}}}}));
    CHECK(!j.at("chunks").contains("TEST"));
    CHECK(j.at("chunks").contains("tri"));
    CHECK_EQ(j.at("strucTabs").at("SHAR").size(), 1u);

    // When every record is dropped, the run fails with the reason.
    image.field(0x100, 0x14, kRdata + 0x340, std::numeric_limits<uint64_t>::max());
    r = generate_image(image);
    CHECK(!r.ok);
    CHECK(r.error.find("outside") != std::string::npos);
}

CM_TEST(template_generator, preserves_cycles_as_references) {
    Image image;
    image.field(0x100, 0x10, kRdata + 0x340, kData); // back edge
    image.put(kDataRaw + 0x220, kData, 8); // self edge
    const auto r = generate_image(image);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    const auto types = Json::parse(r.json).at("types").get<Json>();
    CHECK_EQ(types.size(), 2u);
    CHECK_EQ(types.at("Fixture_35100").at("fields").at(0).at("target").at("struct").get<std::string>(),
             "Fixture");
    CHECK_EQ(types.at("Fixture").at("fields").at(2).at("alternatives").at(0).get<std::string>(),
             "Fixture");
}

CM_TEST(template_generator, bounds_counts_before_traversal) {
    Image image;
    const auto enormous = std::numeric_limits<uint64_t>::max();
    image.field(0x00, 0x01, kRdata + 0x310, kData + 0x200, enormous);
    const auto r = generate_image(image);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    CHECK_EQ(r.warnings.size(), 3u);  // kTab's three records
    CHECK(r.warnings.at(0).find("elements; at most 65536") != std::string::npos);
    CHECK(!Json::parse(r.json).at("chunks").contains("TEST"));

    image.field(0x40, 0x1c, kRdata + 0x330, kData + 0x220, enormous);
    const auto bad = generate_image(image);
    CHECK(!bad.ok);
    CHECK(bad.error.find("too many alternatives") != std::string::npos);

    // Both strucTabs are now unreachable via valid candidate version counts.
    for (size_t offset : {0x20, 0x30, 0x40, 0x80, 0x90, 0xa0, 0xc0, 0xd0})
        image.put(kRdataRaw + offset + 4, 0xffffffff, 4);
    const auto invalid = generate_image(image);
    CHECK(!invalid.ok);
    CHECK(invalid.error.find("No chunk_info") != std::string::npos);
}

CM_TEST(template_generator, cancel_preserves_published_template) {
    Files files;
    files.write(Image{});
    const auto original = generate_struct_template_file(files.exe, files.out);
    if (!original.ok) castlemist::test::fail(__FILE__, __LINE__, original.error);
    std::atomic<bool> cancel{true};
    const auto stopped = generate_struct_template(files.exe, {.progress = {}, .cancel = &cancel});
    CHECK(stopped.cancelled);
    CHECK(!stopped.ok);

    for (const float stop_at : {0.2f, 0.98f}) {
        cancel.store(false);
        const auto r = generate_struct_template_file(files.exe, files.out,
            {.progress = [&](float p) { if (p >= stop_at) cancel.store(true); }, .cancel = &cancel});
        CHECK(!r.ok);
        CHECK(r.cancelled);
        CHECK(!r.error.empty());
        CHECK(r.json.empty());
        std::ifstream in(files.out, std::ios::binary);
        const std::string published{std::istreambuf_iterator<char>(in), {}};
        CHECK(published == original.json);
        CHECK_EQ(std::distance(fs::directory_iterator(files.dir), fs::directory_iterator{}), 2);
    }

    // 1.0 comes after the rename: a cancel then is too late to keep the old file, and the
    // result says what happened, a published template.
    cancel.store(false);
    float last = 0;
    const auto late = generate_struct_template_file(files.exe, files.out,
        {.progress = [&](float p) { last = p; if (p >= 1.0f) cancel.store(true); }, .cancel = &cancel});
    if (!late.ok) castlemist::test::fail(__FILE__, __LINE__, late.error);
    CHECK(!late.cancelled);
    CHECK_EQ(last, 1.0f);
}

CM_TEST(template_generator, write_failures_do_not_replace_the_executable) {
    Files files;
    const Image image;
    files.write(image);
    auto r = generate_struct_template_file(files.exe, files.exe);
    CHECK(!r.ok);
    CHECK(r.error.find("output path identifies the client") != std::string::npos);
    CHECK_EQ(fs::file_size(files.exe), image.bytes.size());

    r = generate_struct_template_file(files.exe, files.dir / "missing" / "template.json");
    CHECK(!r.ok);
    CHECK(!r.error.empty());
    CHECK(r.json.empty());
    CHECK(!fs::exists(files.out));
}

// A target another process holds open for a moment is replaced once it is let go.
CM_TEST(template_generator, waits_for_a_briefly_held_target) {
    Files files;
    files.write(Image{});
    {
        std::ofstream f(files.out, std::ios::binary);
        f << "previous template";
    }
    HANDLE held = CreateFileW(files.out.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    std::thread release([held] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CloseHandle(held);
    });
    const auto r = generate_struct_template_file(files.exe, files.out);
    release.join();
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    std::ifstream in(files.out, std::ios::binary);
    const std::string published{std::istreambuf_iterator<char>(in), {}};
    CHECK(published == r.json);
}

// A cancel while the target is held stops the wait for it, before the next rename attempt.
CM_TEST(template_generator, cancel_stops_waiting_for_a_held_target) {
    Files files;
    files.write(Image{});
    {
        std::ofstream f(files.out, std::ios::binary);
        f << "previous template";
    }
    HANDLE held = CreateFileW(files.out.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    std::atomic<bool> cancel{false};
    std::thread stop;
    const auto start = std::chrono::steady_clock::now();
    const auto r = generate_struct_template_file(files.exe, files.out,
        {.progress = [&](float p) {
             if (p >= 0.98f && !stop.joinable())
                 stop = std::thread([&cancel] {
                     std::this_thread::sleep_for(std::chrono::milliseconds(200));
                     cancel.store(true);
                 });
         },
         .cancel = &cancel});
    const auto waited = std::chrono::steady_clock::now() - start;
    if (stop.joinable()) stop.join();
    CloseHandle(held);
    CHECK(!r.ok);
    CHECK(r.cancelled);
    // Well before the two-second wait would have run out.
    CHECK(waited < std::chrono::milliseconds(1500));
    std::ifstream in(files.out, std::ios::binary);
    const std::string kept{std::istreambuf_iterator<char>(in), {}};
    CHECK(kept == "previous template");
    in.close();
    CHECK_EQ(std::distance(fs::directory_iterator(files.dir), fs::directory_iterator{}), 2);
}

// The call at 1.0 comes once the template is in place; what it throws cannot undo that.
CM_TEST(template_generator, a_throwing_final_progress_call_keeps_the_result) {
    Files files;
    files.write(Image{});
    const auto r = generate_struct_template_file(files.exe, files.out,
        {.progress = [](float p) { if (p >= 1.0f) throw std::runtime_error("progress"); }});
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    std::ifstream in(files.out, std::ios::binary);
    const std::string published{std::istreambuf_iterator<char>(in), {}};
    CHECK(published == r.json);
}

CM_TEST(template_generator, rejects_a_read_only_target) {
    Files files;
    files.write(Image{});
    {
        std::ofstream f(files.out, std::ios::binary);
        f << "previous template";
    }
    fs::permissions(files.out, fs::perms::owner_write, fs::perm_options::remove);
    const auto r = generate_struct_template_file(files.exe, files.out);
    fs::permissions(files.out, fs::perms::owner_write, fs::perm_options::add);
    CHECK(!r.ok);
    CHECK(!r.error.empty());
    std::ifstream in(files.out, std::ios::binary);
    const std::string kept{std::istreambuf_iterator<char>(in), {}};
    CHECK(kept == "previous template");
    CHECK_EQ(std::distance(fs::directory_iterator(files.dir), fs::directory_iterator{}), 2);
}

CM_TEST(template_generator, rejects_bad_section_tables) {
    Image image;
    image.put(kNt + 4, 0xaa64, 2);  // ARM64
    auto r = generate_image(image);
    CHECK(!r.ok);
    CHECK(r.error.find("AMD64") != std::string::npos);

    image = Image{};
    image.put(kNt + 6, 0, 2);  // no sections
    r = generate_image(image);
    CHECK(!r.ok);
    CHECK(r.error.find("invalid PE section table") != std::string::npos);

    image = Image{};
    image.put(kOpt + 56, 0x35400, 4);  // SizeOfImage ends inside .data
    r = generate_image(image);
    CHECK(!r.ok);
    CHECK(r.error.find("truncated or invalid section") != std::string::npos);

    image = Image{};
    image.section(kSections + 40, ".data", kData, 0x800, 0x100, 0x400);  // file bytes in the headers
    r = generate_image(image);
    CHECK(!r.ok);
    CHECK(r.error.find("overlapping PE sections") != std::string::npos);

    image = Image{};
    image.section(kSections + 40, ".data", kData, 0x800, kRdataRaw + 0x400, 0x400);  // .rdata's bytes
    r = generate_image(image);
    CHECK(!r.ok);
    CHECK(r.error.find("overlapping PE sections") != std::string::npos);

    image = Image{};
    image.section(kSections, ".rdata", kBase + 0x100, 0x7a0, kRdataRaw, 0x800);  // inside the headers
    r = generate_image(image);
    CHECK(!r.ok);
    CHECK(r.error.find("overlapping PE sections") != std::string::npos);

    image = Image{};
    image.section(kSections + 40, ".data", kRdata + 0x400, 0x800, kDataRaw, 0x400);  // inside .rdata
    r = generate_image(image);
    CHECK(!r.ok);
    CHECK(r.error.find("overlapping PE sections") != std::string::npos);
}

// A chain of structs from version 1 of kTab, each pointing at the next, `levels` deep, in an
// enlarged .data. Pointers, so that only the walk's own depth limit applies.
Image deep_chain(size_t levels) {
    Image image;
    image.bytes.resize(kDataRaw + 0x4800);
    image.section(kSections + 40, ".data", kData, 0x4800, kDataRaw, 0x4800);
    image.write(kRdataRaw + 0x360, "n");
    image.write(kRdataRaw + 0x368, "S");
    for (size_t i = 0; i < levels; ++i) {
        const size_t at = 0x400 + i * 0x40;
        if (i + 1 < levels) image.field(at, 0x10, kRdata + 0x360, kData + at + 0x40);
        else image.field(at, 0x05, kRdata + 0x360);
        image.field(at + 0x20, 0, kRdata + 0x368);
    }
    image.put(kRdataRaw + kTab + 24, kData + 0x400, 8);
    return image;
}

CM_TEST(template_generator, limits_depth_and_field_count) {
    // Depths 0 to 255 are walked; a 257th level is too deep, and that fails the run.
    auto r = generate_image(deep_chain(256));
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    CHECK_EQ(r.type_count, 2u + 256u);
    r = generate_image(deep_chain(257));
    CHECK(!r.ok);
    CHECK(r.error.find("too large or too deep") != std::string::npos);

    // A nested struct with more fields than the cap and no terminator: its records are
    // dropped (kTab's), the others kept.
    Image image;
    image.bytes.resize(kDataRaw + 0x8800);
    image.section(kSections + 40, ".data", kData, 0x8800, kDataRaw, 0x8800);
    image.write(kRdataRaw + 0x360, "n");
    image.field(0x20, 0x14, kRdata + 0x320, kData + 0x400);  // Fixture.nested -> the long struct
    for (size_t i = 0; i <= 1024; ++i) image.field(0x400 + i * 0x20, 0x05, kRdata + 0x360);
    r = generate_image(image);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    CHECK_EQ(r.warnings.size(), 3u);
    CHECK(r.warnings.at(0).find("too many fields or no terminator") != std::string::npos);
}

// Records the scripts skip are reported, and the document stays what the scripts write.
CM_TEST(template_generator, warns_about_skipped_records) {
    Image image;
    // Room for a 100-slot table in .rdata, with .data's bytes moved past it.
    image.move_data(0x1800);
    image.section(kSections, ".rdata", kRdata, 0x1600, kRdataRaw, 0x1600);
    const auto plain = generate_image(image);
    if (!plain.ok) castlemist::test::fail(__FILE__, __LINE__, plain.error);
    CHECK(plain.warnings.empty());

    // A root with a token64 field (0x25), as in the client's MODL TOOL records.
    image.chunk(0x100, "TOOL", 1, kRdata + 0x1d0);
    image.put(kRdataRaw + 0x1d0, kData + 0x300, 8);
    image.field(0x300, 0x25, kRdata + 0x340);
    image.field(0x320, 0, kRdata + 0x300);
    // A table with 100 versions, one above the scripts' limit.
    image.chunk(0x120, "BIGV", 100, kRdata + 0xc00);
    image.put(kRdataRaw + 0xc00, kData + 0x100, 8);
    // A version count far past any table is not explained (nor read).
    image.chunk(0x130, "HUGE", 0xffffffff, kRdata + 0xc00);
    const auto r = generate_image(image);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    CHECK(r.json == plain.json);
    CHECK_EQ(r.warnings.size(), 2u);
    CHECK(r.warnings.at(0).find("TOOL at 0x140023100 (table 0x1400231D0)") != std::string::npos);
    CHECK(r.warnings.at(0).find("token field") != std::string::npos);
    CHECK(r.warnings.at(1).find("BIGV at 0x140023120") != std::string::npos);
    CHECK(r.warnings.at(1).find("100 versions") != std::string::npos);
}

CM_TEST(template_generator, warns_about_unknown_kinds_and_shared_names) {
    Image image;
    image.field(0x200, 0x31, 0);                               // the unnamed element of Fixture.values
    image.field(0x100, 0x10, kRdata + 0x340, kData + 0x300);   // Fixture_35100.byte -> nested
    image.field(0x300, 0x30, kRdata + 0x340);                  // a nested struct: roots reject 0x30
    image.field(0x320, 0, kRdata + 0x320);
    auto r = generate_image(image);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    const auto types = Json::parse(r.json).at("types");
    CHECK_EQ(types.at("Fixture").at("fields").at(0).at("element").get<std::string>(), "dword");
    CHECK_EQ(types.at("nested").at("fields").at(0).at("kind").get<std::string>(), "dword");
    CHECK_EQ(r.warnings.size(), 2u);
    CHECK(r.warnings.at(0).find("0x31 (first seen in Fixture)") != std::string::npos);
    CHECK(r.warnings.at(1).find("0x30 (first seen in nested)") != std::string::npos);

    // A struct literally named like another's collision key gets a key of its own, and the
    // first keeps its definition.
    image = Image{};
    image.write(kRdataRaw + 0x350, "Fixture_35100");
    image.put(kRdataRaw + kTab + 24, kData + 0x140, 8);
    image.field(0x140, 0, kRdata + 0x350);
    r = generate_image(image);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    CHECK(r.warnings.empty());
    const auto j = Json::parse(r.json);
    CHECK(j.at("types").at("Fixture_35100") == (Json{{"fields", {{{"name", "byte"}, {"kind", "byte"}}}}}));
    CHECK(j.at("types").at("Fixture_35100_140035140") == (Json{{"fields", Json::array()}}));
    CHECK(j.at("chunks").at("TEST") ==
          (Json{{"0", "Fixture"}, {"1", "Fixture_35100_140035140"}, {"2", "Fixture_35100"}}));
}

// A record dropped part-way through cannot take an earlier record's type: its struct with the
// same key had a key of its own, and is gone with the record.
CM_TEST(template_generator, a_dropped_record_keeps_earlier_types) {
    Image image;
    image.write(kRdataRaw + 0x350, "Fixture_35100");
    image.put(kRdataRaw + kOtherTab, kData + 0x140, 8);  // kOtherTab's root is now 0x140
    image.field(0x140, 0x14, kRdata + 0x320, std::numeric_limits<uint64_t>::max());  // unmapped
    image.field(0x160, 0, kRdata + 0x350);
    const auto r = generate_image(image);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    CHECK_EQ(r.warnings.size(), 5u);  // kOtherTab's five candidate records
    for (const auto& w : r.warnings) CHECK(w.find("outside") != std::string::npos);
    const auto j = Json::parse(r.json);
    CHECK(j.at("types").at("Fixture_35100") == (Json{{"fields", {{{"name", "byte"}, {"kind", "byte"}}}}}));
    CHECK_EQ(j.at("types").size(), 2u);
    CHECK(j.at("chunks").at("TEST") == (Json{{"0", "Fixture"}, {"2", "Fixture_35100"}}));
}

// What the template's readers expand in place must have a finite, bounded layout. A record
// whose structs do not is dropped with a warning; pointers may still refer back.
CM_TEST(template_generator, rejects_layouts_readers_cannot_expand) {
    const auto dropped = [](const Image& image, std::string_view why) {
        const auto r = generate_image(image);
        if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
        CHECK_EQ(r.warnings.size(), 3u);  // kTab's three records
        for (const auto& w : r.warnings) {
            if (w.find(why) == std::string::npos) castlemist::test::fail(__FILE__, __LINE__, w);
        }
        const auto j = Json::parse(r.json);
        CHECK(!j.at("chunks").contains("TEST"));
        CHECK(j.at("chunks").contains("tri"));
    };
    const auto kept = [](const Image& image) {
        const auto r = generate_image(image);
        if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
        CHECK(r.warnings.empty());
        CHECK(Json::parse(r.json).at("chunks").contains("TEST"));
    };

    // Fixture holds itself by value: directly, through a fixed array, and through another struct.
    Image image;
    image.field(0x20, 0x14, kRdata + 0x320, kData);
    dropped(image, "contains itself by value");
    image = Image{};
    image.field(0x00, 0x01, kRdata + 0x310, kData, 2);
    dropped(image, "contains itself by value");
    image = Image{};
    image.field(0x20, 0x14, kRdata + 0x320, kData + 0x140);  // Fixture.nested -> nested
    image.field(0x140, 0x14, kRdata + 0x340, kData);         // nested.byte -> Fixture
    image.field(0x160, 0, kRdata + 0x320);
    dropped(image, "contains itself by value");

    // Fixed-array counts and sizes. Fixture_35100 becomes 64 KiB: Fixture holds one, and with
    // 14 more in Fixture.values it stays under 1 MiB; with 17 that array alone is over.
    image = Image{};
    image.field(0x00, 0x01, kRdata + 0x310, kData + 0x200, 65536);
    kept(image);
    image.field(0x00, 0x01, kRdata + 0x310, kData + 0x200, 65537);
    dropped(image, "65537 elements; at most 65536");
    image = Image{};
    image.field(0x100, 0x01, kRdata + 0x340, 0, 0x4000);
    image.field(0x00, 0x01, kRdata + 0x310, kData + 0x100, 14);
    kept(image);
    image.field(0x00, 0x01, kRdata + 0x310, kData + 0x100, 17);
    dropped(image, "larger than 1048576 bytes");

    // A fixed array of a struct with no fields would never move on.
    image = Image{};
    image.field(0x00, 0x01, kRdata + 0x310, kData + 0x120, 4);
    dropped(image, "repeats the empty struct Fixture_35120");
    image.field(0x00, 0x01, kRdata + 0x310, kData + 0x120, 0);
    kept(image);
}

// By-value nesting is bounded too: 64 levels below a root are kept, 65 are not.
CM_TEST(template_generator, limits_by_value_nesting) {
    const auto chain = [](size_t levels) {
        Image image;
        image.bytes.resize(kDataRaw + 0x2000);
        image.section(kSections + 40, ".data", kData, 0x2000, kDataRaw, 0x2000);
        image.write(kRdataRaw + 0x360, "n");
        image.write(kRdataRaw + 0x368, "S");
        for (size_t i = 0; i <= levels; ++i) {
            const size_t at = 0x400 + i * 0x40;
            if (i < levels) image.field(at, 0x14, kRdata + 0x360, kData + at + 0x40);
            else image.field(at, 0x05, kRdata + 0x360);
            image.field(at + 0x20, 0, kRdata + 0x368);
        }
        image.put(kRdataRaw + kTab + 24, kData + 0x400, 8);
        return generate_image(image);
    };
    auto r = chain(64);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    CHECK(r.warnings.empty());
    r = chain(65);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    CHECK_EQ(r.warnings.size(), 3u);
    CHECK(r.warnings.at(0).find("nest more than 64 deep") != std::string::npos);
}

// The installed client, whatever its build: the template generated from it must be one the
// loaders accept. Nothing here depends on the build, so a game patch keeps it valid. Opt-in:
// set GW2_TEST_EXE to the installed Gw2-64.exe.
CM_TEST(template_generator, client_exe) {
    const wchar_t* exe = _wgetenv(L"GW2_TEST_EXE");
    if (!exe || !*exe) SKIP("Set GW2_TEST_EXE to the installed Gw2-64.exe");

    Files files;
    const auto start = std::chrono::steady_clock::now();
    const auto r = generate_struct_template_file(exe, files.out);
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    std::printf("  Generated %zu chunks and %zu types in %.3f s (%llu bytes, timestamp %u, %zu warnings)\n",
                r.chunk_count, r.type_count, seconds.count(),
                static_cast<unsigned long long>(r.exe_size), r.pe_timestamp, r.warnings.size());
    for (const auto& w : r.warnings) std::printf("  warning: %s\n", w.c_str());

    const auto j = Json::parse(r.json);
    CHECK_EQ(j.at("format").get<std::string>(), "gw2packfile");
    CHECK_EQ(j.at("source").at("tool").get<std::string>(), "castlemist");
    CHECK_EQ(j.at("source").at("peTimestamp").get<uint32_t>(), r.pe_timestamp);
    CHECK_EQ(j.at("source").at("size").get<uint64_t>(), r.exe_size);
    CHECK(r.chunk_count > 0);
    CHECK(r.type_count > 0);
    // What the consumers look up: castlemist::tpl requires `types`, the model reader `fileTypes.MODL`.
    CHECK(j.at("types").is_object());
    CHECK(j.at("fileTypes").contains("MODL"));

    // The written file loads as the active template.
    std::string error;
    if (!castlemist::tpl::load_from_file(files.out.string(), error))
        castlemist::test::fail(__FILE__, __LINE__, "load_from_file: " + error);
    const auto loaded = castlemist::tpl::get();
    CHECK(loaded != nullptr);
    CHECK(loaded->at("fileTypes").contains("MODL"));
}

// A frozen exe and the Ghidra template made from it: the generator must reproduce the
// script's output exactly, apart from source.tool. Opt-in, with a pair of its own apart from
// GW2_TEST_EXE so that a game patch cannot turn it red: set GW2_TEST_ORACLE_EXE and
// GW2_TEST_ORACLE_TEMPLATE to an exe and the gen_gw2_json_ghidra.py output made from it.
CM_TEST(template_generator, ghidra_oracle) {
    const wchar_t* exe = _wgetenv(L"GW2_TEST_ORACLE_EXE");
    const wchar_t* oracle = _wgetenv(L"GW2_TEST_ORACLE_TEMPLATE");
    const bool has_exe = exe && *exe;
    const bool has_oracle = oracle && *oracle;
    if (!has_exe && !has_oracle)
        SKIP("Set GW2_TEST_ORACLE_EXE and GW2_TEST_ORACLE_TEMPLATE to an exe and its Ghidra template");
    if (!has_exe || !has_oracle)
        castlemist::test::fail(__FILE__, __LINE__,
            "GW2_TEST_ORACLE_EXE and GW2_TEST_ORACLE_TEMPLATE must be set together");

    std::ifstream in(fs::path(oracle), std::ios::binary);
    CHECK(in.good());
    auto expected = Json::parse(in);
    CHECK_EQ(expected.at("source").at("tool").get<std::string>(), "ghidra");
    const auto start = std::chrono::steady_clock::now();
    const auto r = generate_struct_template(exe);
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start);
    if (!r.ok) castlemist::test::fail(__FILE__, __LINE__, r.error);
    std::printf("  Generated %zu chunks and %zu types in %.3f s (%llu bytes, timestamp %u)\n",
                r.chunk_count, r.type_count, seconds.count(),
                static_cast<unsigned long long>(r.exe_size), r.pe_timestamp);

    // nlohmann::json compares objects as maps, so key order does not matter here.
    auto actual = Json::parse(r.json);
    CHECK_EQ(actual.at("source").at("tool").get<std::string>(), "castlemist");
    expected.at("source").at("tool") = "castlemist";
    if (actual != expected) {
        const auto diff = Json::diff(expected, actual);
        castlemist::test::fail(__FILE__, __LINE__,
            "Mismatch with the Ghidra template at " + diff.at(0).at("path").get<std::string>());
    }
}
