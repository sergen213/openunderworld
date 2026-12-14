#include "anim/Anim.hpp"
#include "formats/AnimGraph.hpp"
#include "formats/Formats.hpp"
#include "formats/Uber.hpp"
#include "render/RenderCommon.hpp"

#include <gtest/gtest.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <thread>

using namespace ou;

namespace {
void put32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(uint8_t(x >> (8 * i)));
}
void put16(std::vector<uint8_t>& v, uint16_t x) { v.push_back(uint8_t(x)); v.push_back(uint8_t(x >> 8)); }
void putf(std::vector<uint8_t>& v, float f) { uint32_t u; std::memcpy(&u, &f, 4); put32(v, u); }
void set32(std::vector<uint8_t>& v, size_t off, uint32_t x) { for (int i = 0; i < 4; ++i) v[off + i] = uint8_t(x >> (8 * i)); }

std::vector<uint8_t> pcd(uint32_t format, uint16_t w, uint16_t h, uint8_t mips, uint16_t flags, std::vector<uint8_t> pixels) {
    std::vector<uint8_t> v;
    put32(v, 0x39444350); put32(v, format); put32(v, uint32_t(pixels.size())); put32(v, 0);
    put16(v, w); put16(v, h); v.push_back(format == 0x15 ? 32 : 0); v.push_back(mips); put16(v, flags);
    v.insert(v.end(), pixels.begin(), pixels.end());
    return v;
}

cdc::Section section(cdc::SectionType t, uint32_t id, const std::vector<uint8_t>& data, const std::vector<uint8_t>& relocs = {}) {
    cdc::Section s{};
    s.type = t;
    s.id = id;
    s.data = data;
    s.relocations = relocs;
    return s;
}
} // namespace

TEST(Texture, Bc1MipChainAndDecode) {
    // 4x4 BC1: c0 = red (0xF800), c1 = blue (0x001F); pixel i uses index i%4. Levels 4x4,2x2,1x1.
    std::vector<uint8_t> block = {0x00, 0xF8, 0x1F, 0x00, 0xE4, 0xE4, 0xE4, 0xE4};
    std::vector<uint8_t> px;
    for (int i = 0; i < 3; ++i) px.insert(px.end(), block.begin(), block.end());
    const auto data = pcd(0x31545844, 4, 4, 2, 3, px);
    const auto t = formats::decodeTexture(section(cdc::SectionType::Texture, 7, data));
    ASSERT_TRUE(t);
    EXPECT_EQ(t->id, 7u);
    EXPECT_EQ(t->format, scene::PixelFormat::BC1);
    ASSERT_EQ(t->mips.size(), 3u);
    EXPECT_EQ(t->mips[1].width, 2u);
    EXPECT_EQ(t->mips[2].data.size(), 8u);
    const auto rgba = formats::toRgba8(t->format, 4, 4, t->mips[0].data);
    ASSERT_EQ(rgba.size(), 64u);
    const uint8_t expect[4][4] = {{255, 0, 0, 255}, {0, 0, 255, 255}, {170, 0, 85, 255}, {85, 0, 170, 255}};
    for (int i = 0; i < 4; ++i) EXPECT_EQ(0, std::memcmp(&rgba[4 * i], expect[i], 4)) << i;
}

TEST(Texture, EncodePcdMatchesStoredHeader) {
    std::vector<uint8_t> px(16 * 6);
    for (size_t i = 0; i < px.size(); ++i) px[i] = uint8_t(i * 7);
    const auto data = pcd(0x35545844, 4, 4, 0, 0x8003, px); // DXT5 cube with the unknown low flag bits set
    const auto h = formats::parsePcdHeader(data);
    ASSERT_TRUE(h);
    EXPECT_EQ(formats::encodePcd(*h, std::span(data).subspan(24)), data);
    // dataSize follows the pixels, not the (stale) parsed header.
    const auto shorter = formats::encodePcd(*h, std::span(px).first(16));
    EXPECT_EQ(formats::parsePcdHeader(shorter)->dataSize, 16u);
    EXPECT_EQ(shorter.size(), 40u);
}

TEST(Texture, Bgra8SwizzleAndBc3Alpha) {
    const auto t = formats::decodeTexture(section(cdc::SectionType::Texture, 1, pcd(0x15, 1, 1, 0, 0, {10, 20, 30, 40})));
    ASSERT_TRUE(t);
    EXPECT_EQ(t->format, scene::PixelFormat::BGRA8);
    EXPECT_EQ(formats::toRgba8(t->format, 1, 1, t->mips[0].data), (std::vector<uint8_t>{30, 20, 10, 40}));
    // BC3 alpha: a0=255, a1=0, all indices 1 -> alpha 0; colour all c0 white.
    std::vector<uint8_t> b = {255, 0, 0x49, 0x92, 0x24, 0x49, 0x92, 0x24, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0};
    const auto rgba = formats::toRgba8(scene::PixelFormat::BC3, 4, 4, b);
    EXPECT_EQ(rgba[0], 255);
    EXPECT_EQ(rgba[3], 0);
}

TEST(Texture, CubeFacesAndBadSizes) {
    // 4x4 DXT1 cube, 2 mips per face (8 + 8 bytes), faces stored one after another; face f filled with f.
    std::vector<uint8_t> px;
    for (uint8_t f = 0; f < 6; ++f) px.insert(px.end(), 16, f);
    const auto cube = formats::decodeTexture(section(cdc::SectionType::Texture, 1, pcd(0x31545844, 4, 4, 1, 0x8003, px)));
    ASSERT_TRUE(cube);
    EXPECT_TRUE(cube->cube);
    ASSERT_EQ(cube->mips.size(), 2u);
    ASSERT_EQ(cube->mips[1].data.size(), 6u * 8);
    EXPECT_EQ(cube->mips[1].data[5 * 8], 5); // level 1 of face 5
    std::string why;
    px.pop_back();
    EXPECT_FALSE(formats::decodeTexture(section(cdc::SectionType::Texture, 1, pcd(0x31545844, 4, 4, 1, 0x8003, px)), &why));
    EXPECT_FALSE(formats::decodeTexture(section(cdc::SectionType::Texture, 1, pcd(0x31545844, 4, 4, 0, 0, std::vector<uint8_t>(9)))));
    EXPECT_FALSE(formats::decodeTexture(section(cdc::SectionType::Texture, 1, {1, 2, 3})));
}

// TEXTURES.md "Validation": a palette and an unknown format are rejected with a reason, not decoded.
TEST(Texture, RejectsPaletteAndUnknownFormat) {
    std::vector<uint8_t> px(8);
    auto data = pcd(0x31545844, 4, 4, 0, 0, px);
    ASSERT_TRUE(formats::decodeTexture(section(cdc::SectionType::Texture, 1, data)));
    std::string why;
    set32(data, 12, 16); // palette size
    EXPECT_FALSE(formats::decodeTexture(section(cdc::SectionType::Texture, 1, data), &why));
    EXPECT_FALSE(why.empty());
    why.clear();
    data = pcd(0x14, 4, 4, 0, 0, px); // D3DFMT_R8G8B8: never used by TRU
    EXPECT_FALSE(formats::decodeTexture(section(cdc::SectionType::Texture, 1, data), &why));
    EXPECT_FALSE(why.empty());
    data = pcd(0x31545844, 4, 4, 0, 0, px);
    data[0] = 'X'; // magic
    EXPECT_FALSE(formats::decodeTexture(section(cdc::SectionType::Texture, 1, data)));
}

namespace {
// Synthetic RenderResource type 26 with the layout documented in MESHES.md:
// one batch of 3 vertices {float3 pos, D3DCOLOR normal, SHORT2 uv}, one primgroup with
// material 0 -> material section 50 -> texture 9 (category 1). drm() views the members: keep the object alive.
struct SynthMesh {
    std::vector<uint8_t> d, rel, md, mrel;
    size_t M = 0, decl = 0, verts = 0, idx = 0, batch = 0, pg = 0;
    SynthMesh() : d(16, 0) { // resource header {Mesh*, tex*, mat*, ?}
        M = d.size();
        d.resize(M + 0x80, 0);
        set32(d, M, 0x6873654D);
        set32(d, M + 0x0C, 3);            // numIndices
        decl = d.size();
        put32(d, 0); put32(d, 0); put16(d, 3); put16(d, 20); put32(d, 0);
        put32(d, 0xD2F7D823); put16(d, 0); put16(d, 2);
        put32(d, 0x36F5E414); put16(d, 12); put16(d, 5);
        put32(d, 0x8317902A); put16(d, 16); put16(d, 0x13);
        verts = d.size();
        const float p[3][3] = {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}};
        for (auto& q : p) {
            for (float f : q) putf(d, f);
            d.insert(d.end(), {127, 0, 128, 0});   // B,G,R: normal (0,-1,0) after *2-1 -> x=R
            put16(d, 2048); put16(d, 1024);       // uv (1, 0.5)
        }
        idx = d.size();
        put16(d, 0); put16(d, 1); put16(d, 2); put16(d, 0);
        batch = d.size();
        d.resize(batch + 0x34, 0);
        set32(d, batch + 0x08, 1);
        set32(d, batch + 0x14, uint32_t(verts - M));
        set32(d, batch + 0x24, uint32_t(decl - M));
        set32(d, batch + 0x28, 3);
        set32(d, batch + 0x30, 1);
        pg = d.size();
        d.resize(pg + 0x40, 0);
        set32(d, pg + 0x14, 1);
        set32(d, pg + 0x28, 0);
        const size_t mats = d.size();
        put32(d, 1); put32(d, 50);
        set32(d, M + 0x6C, uint32_t(pg - M));
        set32(d, M + 0x70, uint32_t(batch - M));
        set32(d, M + 0x78, uint32_t(idx - M));
        d[M + 0x7C] = 1; d[M + 0x7E] = 1;
        put32(rel, 2); for (int i = 0; i < 4; ++i) put32(rel, 0);
        put32(rel, 0); put32(rel, uint32_t(M));
        put32(rel, 8); put32(rel, uint32_t(mats));
        // Material: one texture entry at offset 16, referenced by a type-5 resource relocation.
        md.assign(32, 0);
        set32(md, 16, 9);
        set32(md, 24, 1); // category 1 = diffuse
        put32(mrel, 0); put32(mrel, 0); put32(mrel, 0); put32(mrel, 0); put32(mrel, 1); // table 5
        put32(mrel, (16 / 4) | (5u << 25));
    }
    cdc::Drm drm() const {
        cdc::Drm drm;
        auto s = section(cdc::SectionType::RenderResource, 1, d, rel);
        s.packed = 26u << 1;
        drm.sections.push_back(s);
        drm.sections.push_back(section(cdc::SectionType::Material, 50, md, mrel));
        return drm;
    }
};
void set16(std::vector<uint8_t>& v, size_t off, uint16_t x) { v[off] = uint8_t(x), v[off + 1] = uint8_t(x >> 8); }
} // namespace

TEST(Model, SyntheticMesh) {
    SynthMesh sm;
    auto drm = sm.drm();
    std::vector<std::string> w;
    const auto meshes = formats::decodeModels(drm, w, "synthetic");
    ASSERT_EQ(meshes.size(), 1u) << (w.empty() ? "" : w[0]);
    const auto& m = meshes[0];
    ASSERT_EQ(m.vertices.size(), 3u);
    EXPECT_EQ(m.indices, (std::vector<uint32_t>{0, 1, 2}));
    ASSERT_EQ(m.submeshes.size(), 1u);
    EXPECT_EQ(m.submeshes[0].textureId, 9u);
    EXPECT_FLOAT_EQ(m.vertices[1].position[0], 1);
    EXPECT_NEAR(m.vertices[0].normal[1], -1, 1e-3);
    EXPECT_FLOAT_EQ(m.vertices[0].uv[0], 1);
    EXPECT_FLOAT_EQ(m.vertices[0].uv[1], 0.5f);

    // Without texcoords and without material textures the batch is skipped with a warning.
    set32(sm.d, sm.decl + 32, 0x12345678); // texcoord element -> unknown hash (sections view `d`)
    drm.sections[1].relocations = {};
    w.clear();
    EXPECT_TRUE(formats::decodeModels(drm, w, "synthetic").empty());
    ASSERT_EQ(w.size(), 1u);
    EXPECT_NE(w[0].find("skipped"), std::string::npos);
}

// MESHES.md "Validation": a corrupt index buffer, primgroup, declaration or header drops the resource's meshes with
// a warning naming the error (decodeRenderResources catches decodeModel's cdc::FormatError).
TEST(Model, CorruptMeshesAreDroppedWithAWarning) {
    const auto rejects = [](const char* error, auto&& corrupt) {
        SynthMesh m;
        corrupt(m);
        std::vector<std::string> w;
        EXPECT_TRUE(formats::decodeModels(m.drm(), w, "synthetic").empty()) << error;
        ASSERT_EQ(w.size(), 1u) << error;
        EXPECT_NE(w[0].find(error), std::string::npos) << w[0];
    };
    rejects("index out of vertex range", [](SynthMesh& m) { set16(m.d, m.idx + 4, 3); });
    rejects("primgroup outside index buffer", [](SynthMesh& m) { set32(m.d, m.pg + 0x10, 1); });
    rejects("primgroup count mismatch", [](SynthMesh& m) { set32(m.d, m.batch + 0x08, 2); });
    rejects("vertex declaration without position", [](SynthMesh& m) { set32(m.d, m.decl + 16, 0x11111111); });
    rejects("vertex element outside stride", [](SynthMesh& m) { set16(m.d, m.decl + 28, 18); }); // normal at 18 + 4 > 20
    rejects("no Mesh header", [](SynthMesh& m) { set32(m.d, m.M, 0); });
    rejects("past section end", [](SynthMesh& m) { set32(m.d, m.M + 0x0C, 0x30000); }); // index buffer
    rejects("past section end", [](SynthMesh& m) { set32(m.d, m.batch + 0x28, 1000); }); // vertices
}

// MATERIALS.md "Validation": a texture entry past the material blob throws; through decodeModels the resource's
// meshes are dropped with a warning. A relocation table under 20 bytes has no textures.
TEST(Model, MaterialTextureEntryOutOfRange) {
    SynthMesh m;
    EXPECT_EQ(formats::materialTextures(section(cdc::SectionType::Material, 50, m.md, m.mrel)).size(), 1u);
    set32(m.mrel, 20, (32 / 4) | (5u << 25)); // entry at 32: past the 32-byte blob
    EXPECT_THROW(formats::materialTextures(section(cdc::SectionType::Material, 50, m.md, m.mrel)), cdc::FormatError);
    std::vector<std::string> w;
    EXPECT_TRUE(formats::decodeModels(m.drm(), w, "synthetic").empty());
    EXPECT_EQ(w.size(), 1u);
    const std::vector<uint8_t> shortTable(16);
    EXPECT_TRUE(formats::materialTextures(section(cdc::SectionType::Material, 50, m.md, shortTable)).empty());
}

// ---- Real data (skipped without OU_GAME_DIR) -------------------------------------------
namespace {
const char* gameDir() {
    const char* g = std::getenv("OU_GAME_DIR");
    return g && std::filesystem::exists(std::filesystem::path(g) / "bigfile.000") ? g : nullptr;
}

void checkMeshes(const scene::SceneData& sc) {
    for (const auto& m : sc.meshes) {
        ASSERT_FALSE(m.indices.empty()) << m.origin;
        for (uint32_t i : m.indices) ASSERT_LT(i, m.vertices.size()) << m.origin;
        for (const auto& v : m.vertices) {
            const float n = std::sqrt(v.normal[0] * v.normal[0] + v.normal[1] * v.normal[1] + v.normal[2] * v.normal[2]);
            ASSERT_NEAR(n, 1.f, 1e-3f) << m.origin;
            ASSERT_TRUE(std::isfinite(v.position[0]) && std::isfinite(v.position[1]) && std::isfinite(v.position[2]));
        }
    }
}
} // namespace

// W2-6: every PCD9 texture section in the install (bigfile.000 + patch.000) is re-wrapped twice: from its parsed
// header + raw pixel bytes, and from the decoder's per-level dump (decodeTexture mips reassembled face-major).
// Both must give the section payload back byte for byte.
TEST(RealData, Pcd9RewrapEveryTexture) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    for (const char* archive : {"bigfile.000", "patch.000"}) {
        const auto path = std::filesystem::path(g) / archive;
        if (!std::filesystem::exists(path)) continue;
        const cdc::Bigfile bf(path);
        const auto& recs = bf.records();
        // Sector order with serialised reads (one forward stream on a spinning disk); non-DRM payloads are skipped
        // after a 4-byte peek.
        std::vector<size_t> order(recs.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::ranges::stable_sort(order, {}, [&](size_t i) { return recs[i].sector; });
        std::atomic<size_t> drms{0}, textures{0}, headerSame{0}, dumpSame{0}, undecodable{0}, cubes{0}, next{0};
        std::mutex m, io;
        std::vector<std::string> bad;
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < std::max(1u, std::min(8u, std::thread::hardware_concurrency())); ++t)
            pool.emplace_back([&] {
                for (;;) {
                    size_t i = 0;
                    std::vector<uint8_t> bytes;
                    {
                        std::scoped_lock l(io);
                        for (;;) {
                            const size_t k = next.fetch_add(1);
                            if (k >= order.size()) return;
                            i = order[k];
                            const uint64_t pos = uint64_t(recs[i].sector) << 11;
                            char head[4] = {};
                            std::ifstream f(bf.partPath(uint32_t(pos / cdc::Bigfile::kPartAlignment)), std::ios::binary);
                            f.seekg(std::streamoff(pos % cdc::Bigfile::kPartAlignment));
                            f.read(head, 4);
                            uint32_t version;
                            std::memcpy(&version, head, 4);
                            if (recs[i].size >= 24 && (std::memcmp(head, "CDRM", 4) == 0 || version == cdc::kDrmVersion)) break;
                        }
                        bytes = bf.read(recs[i]);
                    }
                    const auto drm = cdc::parseDrm(std::move(bytes));
                    ++drms;
                    for (const auto& s : drm.sections) {
                        if (s.type != cdc::SectionType::Texture) continue;
                        ++textures;
                        const auto note = [&](const std::string& what) {
                            std::scoped_lock l(m);
                            bad.push_back(std::to_string(recs[i].hash) + " texture " + std::to_string(s.id) + ": " + what);
                        };
                        const auto h = formats::parsePcdHeader(s.data);
                        if (!h || s.data.size() - 24 != h->dataSize) {
                            note("not PCD9 or bytes after the pixel data");
                            continue;
                        }
                        const std::vector<uint8_t> orig(s.data.begin(), s.data.end());
                        if (formats::encodePcd(*h, s.data.subspan(24)) == orig) ++headerSame;
                        else note("header re-wrap differs");
                        const auto t = formats::decodeTexture(s);
                        if (!t) {
                            ++undecodable;
                            continue;
                        }
                        cubes += t->cube;
                        const int faces = t->cube ? 6 : 1;
                        std::vector<uint8_t> pixels;
                        for (int f = 0; f < faces; ++f)
                            for (const auto& mip : t->mips) {
                                const size_t n = mip.data.size() / size_t(faces);
                                pixels.insert(pixels.end(), mip.data.begin() + ptrdiff_t(n * size_t(f)),
                                              mip.data.begin() + ptrdiff_t(n * size_t(f + 1)));
                            }
                        if (formats::encodePcd(*h, pixels) == orig) ++dumpSame;
                        else note("decoded-mip re-wrap differs");
                    }
                }
            });
        for (auto& t : pool) t.join();
        for (const auto& b : bad) ADD_FAILURE() << archive << ": " << b;
        std::printf("[ round trip ] %s: %zu DRMs, %zu PCD9 textures (%zu cube maps); header re-wrap identical %zu, "
                    "decoded-mip re-wrap identical %zu, undecodable %zu, mismatches %zu\n",
                    archive, size_t(drms), size_t(textures), size_t(cubes), size_t(headerSame), size_t(dumpSame),
                    size_t(undecodable), bad.size());
        EXPECT_EQ(headerSame, textures);
        EXPECT_EQ(dumpSame + undecodable, textures);
    }
}

TEST(RealData, LaraTexturesAndModel) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto drm = cdc::parseDrm(*bf.read("pc-w\\lara.drm"));
    int ok = 0;
    for (const auto& s : drm.sections)
        if (s.type == cdc::SectionType::Texture) {
            std::string why;
            const bool decoded = formats::decodeTexture(s, &why).has_value();
            EXPECT_TRUE(decoded) << s.id << ": " << why;
            ok += decoded;
        }
    EXPECT_GT(ok, 150);

    const auto sc = formats::loadDrmScene(bf, "pc-w\\lara.drm");
    ASSERT_EQ(sc.meshes.size(), 7u); // 7 vertex batches in the main Lara model
    checkMeshes(sc);
    float zmax = -1e9f;
    for (const auto& m : sc.meshes) for (const auto& v : m.vertices) zmax = std::max(zmax, v.position[2]);
    EXPECT_NEAR(zmax, 511.0f, 1.0f); // Mesh header boxMax.z = 510.97
    EXPECT_FALSE(sc.textures.empty());
}

TEST(RealData, UnitTerrain) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto sc = formats::loadDrmScene(bf, "pc-w\\l4_pool.drm");
    size_t terrain = 0;
    for (const auto& m : sc.meshes) terrain += m.origin.find("terrain") != std::string::npos;
    EXPECT_GT(terrain, 0u);
    checkMeshes(sc);
    size_t skipped = 0;
    for (const auto& w : sc.warnings) skipped += w.find("skipped (no texcoords") != std::string::npos;
    EXPECT_EQ(skipped, 3u); // sections 13938/13941/13944: level-enclosing boxes, material 0xd78
}

// Terrain normals are SHORT4 with the tangent in each component's low byte (v = 256 normal + tangent + 128, the terrain
// vertex shaders' decode): both come out unit and perpendicular, the binormal completes the frame.
TEST(RealData, PackedTerrainNormalsCarryTheTangent) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto sc = formats::loadDrmScene(bf, "pc-w\\l2_cliffclimb.drm");
    size_t n = 0;
    for (const auto& m : sc.meshes) {
        if (m.origin.find("terrain") == std::string::npos) continue;
        for (const auto& v : m.vertices) {
            const glm::vec3 nn = glm::make_vec3(v.normal), t = glm::make_vec3(v.tangent), b = glm::make_vec3(v.binormal);
            if (glm::length(t) < 0.5f) continue; // degenerate frames in the data
            EXPECT_NEAR(glm::length(nn), 1.0f, 1e-4f);
            EXPECT_NEAR(glm::length(t), 1.0f, 0.03f);
            EXPECT_NEAR(glm::dot(nn, t), 0.0f, 0.03f);
            EXPECT_NEAR(std::abs(glm::dot(b, glm::cross(nn, t))), glm::length(b) * glm::length(glm::cross(nn, t)), 1e-3f);
            if (++n > 2000) return;
        }
    }
    EXPECT_GT(n, 100u);
}

// Intro data type 18 (tru.exe 0x6D1AC0): l3_main_hall's mirror rig 4124 (160_man_shot) and l1_seatop's laptop 1816 (camera record 1).
TEST(RealData, MonitorIntros) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    auto monitor = [&](const char* unit, int32_t uid) -> std::optional<formats::Intro::Monitor> {
        for (const auto& in : formats::parseUnit(cdc::parseDrm(*bf.read(unit))).intros)
            if (in.uniqueId == uid) return in.monitor;
        return std::nullopt;
    };
    const auto mirror = monitor("pc-w\\l3_main_hall.drm", 4124);
    ASSERT_TRUE(mirror);
    EXPECT_TRUE(mirror->mirrorMode);
    EXPECT_FALSE(mirror->useAuthoredMirrorCamera);
    EXPECT_EQ(mirror->mirrorRigIntro, 4124);
    EXPECT_EQ(mirror->mirrorSurfaceIntro, 4125);
    EXPECT_NEAR(mirror->maxOpacity, 0.955f, 1e-3f);
    EXPECT_FLOAT_EQ(mirror->fadeNearDistance, 500.0f);
    EXPECT_FLOAT_EQ(mirror->fadeFarDistance, 1000.0f);
    const auto laptop = monitor("pc-w\\l1_seatop.drm", 1816);
    ASSERT_TRUE(laptop);
    EXPECT_FALSE(laptop->mirrorMode);
    EXPECT_EQ(laptop->cameraRecord, 1);
    EXPECT_FLOAT_EQ(laptop->fieldOfViewDegrees, 27.0f);
    EXPECT_GT(formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\l1_seatop.drm"))).cameraRecords.size(), 1u);
}

// Cell group +0x14 exterior terrains (panorama cylinders), drawn behind everything (tru.exe far depth range).
TEST(RealData, ExteriorTerrain) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    EXPECT_EQ(formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\l2_hubhall.drm"))).exteriorTerrains, (std::vector<uint32_t>{10532, 10533}));
    EXPECT_TRUE(formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\l1_seafloor.drm"))).exteriorTerrains.empty());
    const auto sc = formats::loadLevelScene(bf, "pc-w\\l2_junglehub.drm");
    size_t exterior = 0, other = 0;
    for (const auto& m : sc.meshes)
        for (const auto& s : m.submeshes) (m.origin.find("section 10635 ") != std::string::npos ? exterior : other) += s.exterior;
    EXPECT_EQ(exterior, 5u); // the start's 4 painted quarter cylinders + the light card
    EXPECT_EQ(other, 0u);
}

// Terrain group +0x0C bit 1: shadow-only (tru.exe 0x511810 PCRenderTerrain_DrawColourPass skips it in the colour pass, 0x511E20 PCRenderTerrain_DrawShadowPass keeps it as caster).
// l2_junglehub's stream terrain has four such groups: the canopy occluders over the hub (material 10914) and two more.
TEST(RealData, ShadowOnlyTerrainGroups) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto sc = formats::loadLevelScene(bf, "pc-w\\l2_junglehub.drm");
    size_t shadowOnly = 0, occluders = 0;
    for (const auto& m : sc.meshes)
        for (const auto& s : m.submeshes)
            if (s.shadowOnly) ++shadowOnly, occluders += s.materialId == 10914 && s.castsShadow;
    EXPECT_EQ(shadowOnly, 4u);
    EXPECT_EQ(occluders, 2u);
}

// Model shadow casters (tru.exe 0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists): mesh flags 0x80 / 0x02 and
// primgroup +0x1C bit 1 keep a primgroup out of the shadow lights' caster lists (SubMesh::bakedNoCast, the Original
// atlas). l4_trailstart's baked IMF trees (flags 0x80, primgroups 0x02; material 13387 trunks) are flagged: their
// shadows are in the light maps, and in tru.exe the 180_mex_intro road under them is lit. They stay sun casters
// (castsShadow, Enhanced); the other objects are not flagged.
TEST(RealData, BakedImfModelsCastNoShadows) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto sc = formats::loadLevelScene(bf, "pc-w\\l4_trailstart.drm");
    size_t trunks = 0, trunksFlagged = 0, trunkSunCasters = 0, atlasCasters = 0;
    for (const auto& m : sc.meshes)
        for (const auto& s : m.submeshes) {
            if (s.materialId == 13387) ++trunks, trunksFlagged += s.bakedNoCast, trunkSunCasters += s.castsShadow;
            atlasCasters += s.castsShadow && !s.bakedNoCast;
        }
    EXPECT_GT(trunks, 0u);
    EXPECT_EQ(trunksFlagged, trunks);
    EXPECT_EQ(trunkSunCasters, trunks);
    EXPECT_GT(atlasCasters, 0u);
}

// Light maps read without TEXCOORD1 (formats::loadLevelScene meanLightMaps): l2_cliffclimb's palm kelp (l1_seafloor
// IMF, no TEXCOORD1) reads its atlas 1340 at uv (0, 0), black padding, so it gets the atlas's mean map instead; the
// flushtunnel seaweed bushes (gradient 3176, lit corners) and the kelp with light-map coordinates keep their maps.
TEST(RealData, LightMapsWithoutCoordinatesReadTheMean) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto sc = formats::loadLevelScene(bf, "pc-w\\l2_cliffclimb.drm");
    auto texture = [&](uint32_t id) -> const scene::TextureData* {
        for (const auto& t : sc.textures)
            if (t.id == id) return &t;
        return nullptr;
    };
    size_t palm = 0, bush = 0, straight = 0;
    for (const auto& m : sc.meshes)
        for (const auto& s : m.submeshes) {
            if (m.origin.find("palmkelpInstGroup") != std::string::npos) {
                ++palm;
                ASSERT_EQ(s.instanceTextures[0], 1340u | 0x40000000u);
                const auto* t = texture(s.instanceTextures[0]);
                ASSERT_NE(t, nullptr);
                ASSERT_EQ(t->mips.size(), 1u);
                const auto& px = t->mips[0].data;
                EXPECT_GT(px[0] + px[1] + px[2], 3 * 60); // lit, not the padding's black
            }
            if (m.origin.find("seaweedbushInstGroup") != std::string::npos) {
                ++bush;
                EXPECT_EQ(s.instanceTextures[0] & 0x40000000u, 0u);
            }
            if (m.origin.find("pacifickelp_straightInstGroup") != std::string::npos) {
                ++straight;
                EXPECT_EQ(s.instanceTextures[0] & 0x40000000u, 0u);
            }
        }
    EXPECT_EQ(palm, 24u);
    EXPECT_GT(bush, 0u);
    EXPECT_GT(straight, 0u);
}

// Back-/depth-buffer samplers (source 1, cls 9 / 10) bind the screen copy; their textureId (2 in l2_cliffclimb materials
// 8035 / 10930) is never sampled, so loadTextures does not look it up (OU-REN-009: "texture 2 not found in loaded DRMs").
TEST(Formats, RenderTargetSamplersNeedNoTexture) {
    EXPECT_TRUE(scene::readsRenderTarget({.reg = 8, .source = 1, .cls = 9, .textureId = 2}));
    EXPECT_TRUE(scene::readsRenderTarget({.reg = 7, .source = 1, .cls = 10, .textureId = 2}));
    EXPECT_FALSE(scene::readsRenderTarget({.reg = 0, .source = 1, .cls = 5, .textureId = 2})); // reflection slot
    EXPECT_FALSE(scene::readsRenderTarget({.reg = 0, .source = 0, .cls = 9, .textureId = 2}));
    EXPECT_FALSE(scene::readsRenderTarget({.reg = 0, .source = 2, .cls = 10, .textureId = 2}));
}

TEST(RealData, NoMissingTextureWarningsForRenderTargets) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    for (const char* unit : {"pc-w\\l2_cliffclimb.drm", "pc-w\\l2_flushtunnel.drm"}) {
        const auto sc = formats::loadLevelScene(bf, unit);
        bool target = false;
        for (const auto& m : sc.materials)
            for (const auto& s : m.samplers) target |= scene::readsRenderTarget(s) && s.textureId == 2;
        EXPECT_TRUE(target) << unit; // the repro case is still present
        for (const auto& w : sc.warnings) EXPECT_EQ(w.find("texture 2 not found"), std::string::npos) << unit << ": " << w;
    }
}

// Batch LOD (batch +0x00 / +0x04, tru.exe 0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists): viking_thrall's model 14580 holds three LODs of 5 batches each,
// [0, 3160.56], [3160.56, 4740.83], [4740.83, 3.16e9], measured from the Mesh header +0x10 centre; at any distance the
// renderers' selection (render::lodShown) draws exactly one of them, also with the model moved (instance matrix).
TEST(RealData, BatchLodRanges) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto sc = formats::loadDrmScene(bf, "pc-w\\viking_thrall.drm");
    struct Gpu { glm::mat4 model{1.0f}; glm::vec3 center{0.0f}; float lodNear = 0, lodFar = 0; glm::vec3 lodOffset{0.0f}; };
    std::vector<Gpu> lods;
    const glm::mat4 at = glm::translate(glm::mat4(1.0f), glm::vec3(1000, -2000, 300));
    glm::vec3 centre(0.0f); // the model's centre in the world
    for (const auto& m : sc.meshes) {
        if (m.origin.find("#section 14580 ") == std::string::npos) continue;
        // .center: any per-batch point (a vertex); the LOD point is the model's, whatever it is
        Gpu gm{at, glm::vec3(at * glm::vec4(m.vertices[0].position[0], m.vertices[0].position[1], m.vertices[0].position[2], 1))};
        render::setLod(gm, m);
        centre = glm::vec3(at * glm::vec4(m.lodCentre[0], m.lodCentre[1], m.lodCentre[2], 1));
        lods.push_back(gm);
    }
    ASSERT_EQ(lods.size(), 15u);
    std::map<float, int> byNear;
    for (const auto& l : lods) ++byNear[l.lodNear];
    ASSERT_EQ(byNear.size(), 3u);
    EXPECT_EQ(byNear.begin()->first, 0.0f);
    EXPECT_NEAR(std::next(byNear.begin())->first, 3160.556f, 0.01f);
    EXPECT_NEAR(byNear.rbegin()->first, 4740.834f, 0.01f);
    for (const auto& l : lods) EXPECT_LT(glm::distance(l.center + l.lodOffset, centre), 0.01f);
    for (const float d : {100.0f, 3000.0f, 3500.0f, 4700.0f, 5000.0f, 50000.0f}) {
        const glm::vec3 eye = centre + glm::vec3(0, d, 0);
        std::set<float> shown;
        int n = 0;
        for (const auto& l : lods)
            if (render::lodShown(l, eye)) shown.insert(l.lodNear), ++n;
        EXPECT_EQ(shown.size(), 1u) << d;
        EXPECT_EQ(n, 5) << d;
        EXPECT_EQ(*shown.begin(), d < 3160.556f ? 0.0f : d < 4740.834f ? std::next(byNear.begin())->first : byNear.rbegin()->first) << d;
    }
}

TEST(RealData, Bgra8ChannelOrder) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto drm = cdc::parseDrm(*bf.read("pc-w\\streamgroups\\l2_maproom_second_maproom.drm"));
    // Texture 0xcb3 is a 1024x1024 A8R8G8B8 tangent-space normal map: mean must be blue (~127,128,240).
    for (const auto& s : drm.sections)
        if (s.type == cdc::SectionType::Texture && s.id == 0xcb3) {
            const auto t = formats::decodeTexture(s);
            ASSERT_TRUE(t);
            ASSERT_EQ(t->format, scene::PixelFormat::BGRA8);
            const auto px = formats::toRgba8(t->format, t->mips[0].width, t->mips[0].height, t->mips[0].data);
            double sum[3] = {};
            for (size_t i = 0; i < px.size(); i += 4) for (int k = 0; k < 3; ++k) sum[k] += px[i + k];
            const double n = double(px.size() / 4);
            EXPECT_NEAR(sum[0] / n, 127, 10);
            EXPECT_NEAR(sum[1] / n, 128, 10);
            EXPECT_GT(sum[2] / n, 220);
            return;
        }
    FAIL() << "texture 0xcb3 not found";
}

// ---- Levels ---------------------------------------------------------------------------
namespace {
struct Ext { uint32_t patch, section, target; };
// Relocation table: internal {patch -> target}, external, and type-5 resource refs {patch, type}.
std::vector<uint8_t> relocs(std::vector<std::pair<uint32_t, uint32_t>> in, std::vector<Ext> ex = {},
                            std::vector<std::pair<uint32_t, uint32_t>> res = {}) {
    std::vector<uint8_t> v;
    put32(v, uint32_t(in.size())); put32(v, uint32_t(ex.size())); put32(v, 0); put32(v, 0); put32(v, uint32_t(res.size()));
    for (auto [p, t] : in) { put32(v, p); put32(v, t); }
    for (auto e : ex) { put32(v, e.section | (e.patch / 4 & 0x3FFFF) << 14); put32(v, (e.patch / 4 >> 18) | e.target << 6); }
    for (auto [p, type] : res) put32(v, p / 4 | type << 25);
    return v;
}
void setf(std::vector<uint8_t>& v, size_t off, float f) { uint32_t u; std::memcpy(&u, &f, 4); set32(v, off, u); }
} // namespace

TEST(Level, ParseUnitIntrosStreamGroupsImfs) {
    // Section 0: Level (+0x74 -> unit data, +0x90 -> cell group data).
    std::vector<uint8_t> level(0x94), unitData(0x30 + 2 * 0x90), cells(0x110);
    const auto levelRel = relocs({}, {{0x74, 1, 0}, {0x90, 2, 0}});
    // Unit data: 2 intros at 0x30 (first list), second list empty.
    set32(unitData, 0x0C, 2);
    for (int k = 0; k < 2; ++k) {
        const size_t b = 0x30 + 0x90 * k;
        setf(unitData, b + 8, 1.5f * k);                    // rotation z
        setf(unitData, b + 0x10, 100.f + k);                // position x
        setf(unitData, b + 0x18, -50.f);                    // position z
        for (int i = 0; i < 3; ++i) setf(unitData, b + 0x40 + 4 * i, 2.f);
        unitData[b + 0x50] = uint8_t(k ? 0xFA : 3), unitData[b + 0x51] = uint8_t(k ? 0xFF : 0); // 3, marker
        set32(unitData, b + 0x58, 5000 + k);
        unitData[b + 0x71] = k ? 0x10 : 0;
    }
    const auto unitRel = relocs({{0x10, 0x30}});
    // Cell group: header @0x20 (2 stream groups, 1 IMF), stream groups @0x40, IMF @0x80, strings @0xF0.
    set32(cells, 0x20 + 0x0C, 2);
    set32(cells, 0x20 + 0x1C, 1);
    for (int i = 0; i < 4; ++i) setf(cells, 0x80 + 4 * (5 * i), 1.f); // identity
    setf(cells, 0x80 + 0x30, 10.f), setf(cells, 0x80 + 0x34, 20.f), setf(cells, 0x80 + 0x38, 30.f);
    set32(cells, 0x80 + 0x48, 77);
    std::memcpy(&cells[0xF0], "unit_group_a", 13);
    std::memcpy(&cells[0x100], "bush", 5);
    const auto cellRel = relocs({{0x00, 0x20}, {0x08, 0x40}, {0x18, 0x80}, {0x40 + 20 + 12, 0xF0}, {0x80 + 0x44, 0x100}});

    cdc::Drm d;
    d.sections = {section(cdc::SectionType::General, 0, level, levelRel), section(cdc::SectionType::DtpData, 9, unitData, unitRel),
                  section(cdc::SectionType::General, 0, cells, cellRel)};
    const auto u = formats::parseUnit(d);
    ASSERT_EQ(u.intros.size(), 2u);
    EXPECT_EQ(u.intros[0].objectId, 3u);
    EXPECT_EQ(u.intros[1].objectId, formats::kMarkerObjectId);
    EXPECT_EQ(u.intros[1].uniqueId, 5001);
    EXPECT_FLOAT_EQ(u.intros[1].position[0], 101.f);
    EXPECT_FLOAT_EQ(u.intros[1].position[2], -50.f);
    EXPECT_FLOAT_EQ(u.intros[1].rotation[2], 1.5f);
    EXPECT_FALSE(u.intros[0].scaled());
    EXPECT_TRUE(u.intros[1].scaled());
    EXPECT_EQ(u.streamGroups, (std::vector<std::string>{"unit_group_a"})); // entry 0 has no stream file
    ASSERT_EQ(u.imfs.size(), 1u);
    EXPECT_EQ(u.imfs[0].dtpId, 77u);
    EXPECT_EQ(u.imfs[0].name, "bush");
    EXPECT_FLOAT_EQ(u.imfs[0].matrix[0], 1.f);
    EXPECT_FLOAT_EQ(u.imfs[0].matrix[13], 20.f); // D3D row 3 = column-major translation

    // Missing Level pointers and truncated intro arrays are errors, not garbage.
    d.sections[0] = section(cdc::SectionType::General, 0, level);
    EXPECT_THROW(formats::parseUnit(d), cdc::FormatError);
    d.sections[0] = section(cdc::SectionType::General, 0, level, levelRel);
    set32(unitData, 0x0C, 3);
    EXPECT_THROW(formats::parseUnit(d), cdc::FormatError);
}

// Unit lights (LEVELS.md "Lights"): records at unit data +0x04 with a light DTP (+0x48 resource reference).
TEST(Level, ParseUnitLights) {
    std::vector<uint8_t> level(0x94), unitData(0x400), cells(0x40);
    const auto levelRel = relocs({}, {{0x74, 1, 0}, {0x90, 2, 0}});
    setf(level, 0x80, 300.f); // Level+0x80: tru.exe's frame origin, the sun cookie's
    set32(unitData, 0x00, 3);                          // numLights
    std::vector<std::pair<uint32_t, uint32_t>> in{{0x04, 0x40}}, res;
    for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t r = 0x100 + 0xE0 * k;
        in.push_back({0x40 + 4 * k, r});
        for (int i = 0; i < 3; ++i) setf(unitData, r + 4 * (5 * i), 1.f); // rows X, Y, Z = identity
        setf(unitData, r + 0x30, 100.f * k), setf(unitData, r + 0x38, 50.f);
        set32(unitData, r + 0x48, 101 + k);
        res.push_back({r + 0x48, uint32_t(cdc::SectionType::DtpData)});
    }
    // Light 0: colour + intensity + radius overrides on the record.
    unitData[0x100 + 0x50] = 1, setf(unitData, 0x100 + 0x4C, 2.f);
    unitData[0x100 + 0x51] = 255, unitData[0x100 + 0x52] = 0, unitData[0x100 + 0x53] = 51, unitData[0x100 + 0x54] = 1;
    setf(unitData, 0x100 + 0x58, 1234.f), unitData[0x100 + 0x5C] = 1;
    std::vector<std::vector<uint8_t>> dtps(3, std::vector<uint8_t>(0x14E4));
    for (uint32_t k = 0; k < 3; ++k) {
        auto& t = dtps[k];
        set32(t, 0, k);                                // 0 point, 1 spot, 2 sun
        setf(t, 0x04, 3000.f), setf(t, 0x08, 1.f), setf(t, 0x0C, 1.0f), setf(t, 0x10, 1.5f), setf(t, 0x14, 200.f);
        t[0x18] = t[0x19] = t[0x1A] = 255;
        for (int i = 0; i < 255; ++i) setf(t, 0x1C + 4 * i, 1.f - i / 255.f);
    }
    dtps[1][0x41C] = 1, setf(dtps[1], 0x420, 0.5f);    // spot flickers
    for (int i = 0; i < 256; ++i) setf(dtps[1], 0x424 + 4 * i, 0.5f);
    dtps[2][0x824] = 1, set32(dtps[2], 0x828, 0x77), setf(dtps[2], 0x82C, 12.f); // sun cookie texture 0x77
    set32(cells, 0x20 + 0x0C, 0), set32(cells, 0x20 + 0x1C, 0);
    // section() keeps spans: the relocation tables must outlive parseUnit.
    const auto unitRel = relocs(in, {}, res), cellRel = relocs({{0x00, 0x20}});
    std::vector<std::vector<uint8_t>> dtpRel;
    for (uint32_t k = 0; k < 3; ++k)
        dtpRel.push_back(k == 2 ? relocs({}, {}, {{0x828, uint32_t(cdc::SectionType::Texture)}}) : relocs({}));
    cdc::Drm d;
    d.sections = {section(cdc::SectionType::General, 0, level, levelRel), section(cdc::SectionType::DtpData, 9, unitData, unitRel),
                  section(cdc::SectionType::General, 0, cells, cellRel)};
    for (uint32_t k = 0; k < 3; ++k) d.sections.push_back(section(cdc::SectionType::DtpData, 101 + k, dtps[k], dtpRel[k]));
    const auto u = formats::parseUnit(d);
    const auto& e = u.environment;
    ASSERT_EQ(e.lights.size(), 2u);
    const auto& p = e.lights[0];
    EXPECT_EQ(p.type, 0);
    EXPECT_FLOAT_EQ(p.radius, 1234.f);
    EXPECT_FLOAT_EQ(p.color[0], 2.f);
    EXPECT_FLOAT_EQ(p.color[2], 2.f * 51 / 255.f);
    EXPECT_FLOAT_EQ(p.position[2], 50.f);
    ASSERT_EQ(p.falloff.size(), 256u);
    EXPECT_EQ(p.falloff[0], 255);
    EXPECT_EQ(p.falloff[128], 127); // round((1 - 128/255) * 255)
    EXPECT_EQ(p.falloff[255], 0);
    EXPECT_TRUE(p.flicker.empty());
    const auto& s = e.lights[1];
    EXPECT_EQ(s.type, 1);
    EXPECT_FLOAT_EQ(s.radius, 3000.f);
    EXPECT_FLOAT_EQ(s.position[0], 100.f);
    EXPECT_FLOAT_EQ(s.direction[2], 1.f);
    EXPECT_FLOAT_EQ(s.coneOuter, 1.5f);
    EXPECT_FLOAT_EQ(s.nearWidth, 200.f);
    EXPECT_FLOAT_EQ(s.flickerRate, 0.5f);
    ASSERT_EQ(s.flicker.size(), 256u);
    EXPECT_TRUE(e.sun);
    EXPECT_EQ(e.sunCookie, 0x77u);
    EXPECT_FLOAT_EQ(e.cookieScale, 12.f);
    EXPECT_FLOAT_EQ(e.sunOrigin[0], 300.f); // Level+0x80, not the record position
    EXPECT_FLOAT_EQ(e.sunAxes[1][1], 1.f);
}

// LEVELS.md / LIGHTING.md "Validation": parseUnit throws cdc::FormatError on a malformed nav graph, nav link, portal
// name, irradiance region / probe or light DTP instead of reading garbage; a light whose DTP is absent is skipped.
TEST(Level, RejectsMalformedNavPortalsIrradianceAndLightDtps) {
    using cdc::SectionType;
    std::vector<uint8_t> level(0x94), unitData(0x400), cells(0x40), nav(0x200), irr(0x200), terrain(0x110);
    set32(cells, 0x1C, 50); // cell group +0x1C: the irradiance DTP (resource reference)
    const auto cellRel = relocs({{0x00, 0x20}}, {}, {{0x1C, uint32_t(SectionType::DtpData)}});
    std::vector<Ext> levelPtrs{{0x74, 1, 0}, {0x90, 2, 0}};
    std::vector<uint8_t> levelRel, unitRel = relocs({}), navRel = relocs({}), irrRel = relocs({}), terrainRel = relocs({});
    std::vector<uint8_t> lightDtp; // absent while empty
    const std::vector<uint8_t> noRel = relocs({});
    cdc::Drm d;
    const auto parse = [&] {
        levelRel = relocs({}, levelPtrs);
        d.sections = {section(SectionType::General, 0, level, levelRel), section(SectionType::DtpData, 9, unitData, unitRel),
                      section(SectionType::General, 0, cells, cellRel), section(SectionType::General, 0, nav, navRel),
                      section(SectionType::DtpData, 50, irr, irrRel), section(SectionType::General, 0, terrain, terrainRel)};
        if (!lightDtp.empty()) d.sections.push_back(section(SectionType::DtpData, 60, lightDtp, noRel));
        return formats::parseUnit(d);
    };
    EXPECT_NO_THROW(parse()) << "the minimal unit parses";

    // Nav graph: Level+0x60 -> {-1, ...}, resource at +0x1C {u8 0 = little-endian, ..., +4 u32 version 8, +8 count}.
    levelPtrs.push_back({0x60, 3, 0});
    set32(nav, 0, 0xFFFFFFFF);
    set32(nav, 0x20, 7);
    EXPECT_THROW(parse(), cdc::FormatError) << "version 7";
    set32(nav, 0x20, 8), nav[0x1C] = 1;
    EXPECT_THROW(parse(), cdc::FormatError) << "big-endian";
    nav[0x1C] = 0;
    set32(nav, 0x24, 1), set32(nav, 0x28 + 8, 0x1000); // one graph whose areas run past the section
    EXPECT_THROW(parse(), cdc::FormatError) << "graph past the section";
    set32(nav, 0x24, 0);
    EXPECT_TRUE(parse().navGraphs.empty());

    // Nav links: unit data +0x44 count, +0x48 -> record pointers; a record has 2 or 4 points (+0x6C).
    set32(unitData, 0x44, 1);
    unitRel = relocs({{0x48, 0x100}, {0x100, 0x110}});
    set32(unitData, 0x110 + 0x6C, 3);
    EXPECT_THROW(parse(), cdc::FormatError) << "3 points";
    set32(unitData, 0x110 + 0x6C, 2);
    EXPECT_EQ(parse().navLinks.size(), 1u);
    set32(unitData, 0x44, 2);
    EXPECT_THROW(parse(), cdc::FormatError) << "second record pointer missing";
    set32(unitData, 0x44, 0);

    // Portals: Level+0 -> Terrain {i16, i16 count, -> 0x100-byte portals}; the unit name must end within 128 bytes.
    levelPtrs.push_back({0x00, 5, 0});
    std::fill(terrain.begin() + 0x10, terrain.end(), uint8_t('a'));
    terrain[2] = 1;
    terrainRel = relocs({{4, 0x10}});
    EXPECT_THROW(parse(), cdc::FormatError) << "name not terminated";
    terrain[0x10 + 20] = 0;
    const auto withPortal = parse();
    ASSERT_EQ(withPortal.portals.size(), 1u);
    EXPECT_EQ(withPortal.portals[0].toUnit, std::string(20, 'a'));
    terrain[2] = 2;
    EXPECT_THROW(parse(), cdc::FormatError) << "second portal past the section";
    terrain[2] = 1;

    // Irradiance DTP {u32 regions, root*, region*[]}: regions and probes must point into the DTP itself.
    set32(irr, 0, 1);
    irrRel = relocs({}, {{8, 0, 0}});
    EXPECT_THROW(parse(), cdc::FormatError) << "region outside its DTP";
    irrRel = relocs({});
    EXPECT_THROW(parse(), cdc::FormatError) << "region pointer missing";
    set32(irr, 0x10 + 0x20, 1);
    irrRel = relocs({{8, 0x10}}, {{0x34, 0, 0}});
    EXPECT_THROW(parse(), cdc::FormatError) << "probe outside its DTP";
    irrRel = relocs({{8, 0x10}, {0x34, 0x80}});
    EXPECT_EQ(parse().environment.irradiance.probes.size(), 1u);

    // Lights: unit data +0 count, +4 -> record pointers; record +0x48 = light DTP (resource reference).
    set32(unitData, 0x00, 1), set32(unitData, 0x200 + 0x48, 60);
    for (int i = 0; i < 3; ++i) setf(unitData, 0x200 + 4 * (5 * i), 1.f);
    unitRel = relocs({{0x04, 0x40}, {0x40, 0x200}}, {}, {{0x248, uint32_t(SectionType::DtpData)}});
    EXPECT_TRUE(parse().environment.lights.empty()) << "DTP absent: skipped";
    lightDtp.assign(0x100, 0); // a point light DTP without its 0x1C.. falloff table
    EXPECT_THROW(parse(), cdc::FormatError) << "short light DTP";
}

TEST(Level, ObjectRenderModelsFollowsObjectBase) {
    constexpr uint32_t kDtp = 7, kRender = 12;
    std::vector<uint8_t> object(0x8C), root(0xB8), model(0x68), modelNoRender(0x68);
    set32(object, 0, 10);
    root[0xA0] = 2;
    set32(root, 0xB0, 11), set32(root, 0xB4, 12);
    set32(model, 0x64, 500);
    cdc::Drm d;
    const auto objRel = relocs({}, {}, {{0, kDtp}}), rootRel = relocs({{0xA4, 0xB0}}, {}, {{0xB0, kDtp}, {0xB4, kDtp}}),
               modelRel = relocs({}, {}, {{0x64, kRender}});
    d.sections = {section(cdc::SectionType::Object, 572, object, objRel), section(cdc::SectionType::DtpData, 10, root, rootRel),
                  section(cdc::SectionType::DtpData, 11, model, modelRel), section(cdc::SectionType::DtpData, 12, modelNoRender)};
    EXPECT_EQ(formats::objectRenderModels(d), (std::vector<uint32_t>{500, 0}));
    set32(root, 0, 0x10801004); // triggervolume's oflags
    d.sections[1].data = root;
    EXPECT_EQ(formats::objectFlags(d), 0x10801004u);
    EXPECT_TRUE(formats::objectFlags(d) & formats::kObjectHiddenAtBirth);
    d.sections.erase(d.sections.begin());
    EXPECT_TRUE(formats::objectRenderModels(d).empty()); // no object section
    EXPECT_EQ(formats::objectFlags(d), 0u);
}

TEST(Model, MaterialStateFromBlob) {
    // blob +0x38 blend mode, +0x40 flags, +0x4C alpha threshold (PCStateManager_SetBlendMode 0x527A80).
    auto state = [](uint32_t mode, uint32_t flags, uint8_t ref) {
        std::vector<uint8_t> blob(0x60);
        set32(blob, 0x38, mode), set32(blob, 0x40, flags);
        blob[0x4C] = ref;
        return formats::materialState(section(cdc::SectionType::Material, 1, blob));
    };
    auto s = state(0, 0x1024, 127);
    EXPECT_EQ(s.blend, scene::Blend::Opaque);
    EXPECT_EQ(s.alphaRef, 0);       // mode 0: no alpha test
    EXPECT_FALSE(s.doubleSided);
    s = state(1, 0x10a5, 127);      // alpha-tested foliage (ballcourt 13395)
    EXPECT_EQ(s.blend, scene::Blend::Opaque);
    EXPECT_EQ(s.alphaRef, 127);
    EXPECT_TRUE(s.doubleSided);     // flags 0x80
    s = state(2, 0x10bc, 127);      // blended leaves (ballcourt 13393)
    EXPECT_EQ(s.blend, scene::Blend::Alpha);
    EXPECT_EQ(s.alphaRef, 1);
    EXPECT_EQ(state(4, 0, 0).blend, scene::Blend::Alpha);
    EXPECT_EQ(state(5, 0, 0).blend, scene::Blend::Additive);
    EXPECT_EQ(state(8, 0, 0).blend, scene::Blend::Average);
    EXPECT_EQ(state(8, 0, 0).alphaRef, 0);
    EXPECT_TRUE(state(0, 0x800, 0).doubleSided); // "render twice"
    // Shadow casters: +0x44 bit 0x40000000 and blend mode < 4 (0x50F7C0 cdc::PCRenderModelInstance::BuildDrawLists / 0x511E20 PCRenderTerrain_DrawShadowPass).
    auto caster = [](uint32_t mode, uint32_t flags44) {
        std::vector<uint8_t> blob(0x60);
        set32(blob, 0x38, mode), set32(blob, 0x44, flags44);
        return formats::materialState(section(cdc::SectionType::Material, 1, blob)).castsShadow;
    };
    EXPECT_TRUE(caster(0, 0xd0000000));  // l2_cliffhall_b rock 8191
    EXPECT_FALSE(caster(0, 0x10000000)); // l2_junglehub backdrop card 10539
    EXPECT_FALSE(caster(4, 0xd0000001)); // blended
    EXPECT_TRUE(caster(3, 0x40000000));
    EXPECT_EQ(formats::materialState(section(cdc::SectionType::Material, 1, std::vector<uint8_t>(8))).blend,
              scene::Blend::Opaque); // too short: defaults
}

TEST(Level, IntroMatrixMatchesExeOrder) {
    formats::Intro in{};
    in.rotation[0] = float(M_PI / 2), in.rotation[2] = float(M_PI / 2);
    in.position[0] = 1, in.position[1] = 2, in.position[2] = 3;
    in.scale[0] = in.scale[1] = in.scale[2] = 3;
    float m[16];
    formats::introMatrix(in, m);
    // Rz first (+X -> +Y), then Rx (+Y -> +Z): column 0 = +Z. Scale ignored without flag 0x10.
    EXPECT_NEAR(m[0], 0, 1e-6); EXPECT_NEAR(m[1], 0, 1e-6); EXPECT_NEAR(m[2], 1, 1e-6);
    EXPECT_FLOAT_EQ(m[12], 1); EXPECT_FLOAT_EQ(m[14], 3); EXPECT_FLOAT_EQ(m[15], 1);
    in.flags[1] = 0x10;
    formats::introMatrix(in, m);
    EXPECT_NEAR(m[2], 3, 1e-5);
}

TEST(Level, ObjectList) {
    const auto l = formats::parseObjectList("3\r\n1,generalbank\r\n8,Lara\r\n567,ca_skydome_a\r\n");
    ASSERT_EQ(l.size(), 3u);
    EXPECT_EQ(l.at(8), "lara");
    EXPECT_EQ(l.at(567), "ca_skydome_a");
}

TEST(RealData, PatchOverridesBigfile) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    ASSERT_TRUE(bf.hasPatch());
    EXPECT_EQ(bf.read("pc-w\\l2_puzzleroom.drm")->size(), 13751556u); // patch.000 copy
}

TEST(RealData, LevelL4PoolInstancesOnTerrain) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto u = formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\l4_pool.drm")));
    EXPECT_EQ(u.intros.size(), 174u);
    EXPECT_TRUE(u.streamGroups.empty());
    EXPECT_TRUE(u.imfs.empty());

    const auto sc = formats::loadLevelScene(bf, "pc-w\\l4_pool.drm");
    checkMeshes(sc);
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    size_t placed = 0, sections = 0;
    for (const auto& m : sc.meshes) {
        if (m.origin.find("terrain") != std::string::npos)
            for (const auto& v : m.vertices)
                for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], v.position[k]), hi[k] = std::max(hi[k], v.position[k]);
        const bool live = m.origin.find("@intro") != std::string::npos && m.origin.find("@dormant") == std::string::npos;
        const bool section = m.origin.find(" @section ") != std::string::npos; // jointed uber sections' own models
        placed += live && !section, sections += live && section;
    }
    // fx_* proxies (oflags 0x40000000, never drawn by tru.exe 0x5B5CA0 cdc::InstanceDrawable::GetDrawFlags) are not placed; dormant intros (+0x72 0x80: not
    // introduced at load, 0x5C2360 Unit_IntroduceInstancesAtLoad) are tagged " @dormant": the 10 cinematic props parked at (0, 0, -11542), the revisit
    // snake heads 5632 / 5633, panther thrall 5645, ...; 10 meshes of live uber sections drawn with a model other than
    // the object's own (" @section <k>", every section is an instance of its model: LEVELS.md "Uber sections"); the
    // snake heads' unjointed section 2 brought it from 8.
    EXPECT_EQ(sections, 10u);
    EXPECT_EQ(placed, 28u);
    // Intro +0x72 & 0x10 always hides the instance (both game notifiers, 0x5BCC30 INSTANCE_IntroduceInstance): l4_pool's 13 thrall generators.
    size_t flagged = 0;
    for (const auto& in : u.intros) {
        if (in.objectId == formats::kMarkerObjectId || !formats::introHidden(in)) continue;
        ++flagged;
        const std::string tag = " @intro " + std::to_string(in.uniqueId);
        for (const auto& m : sc.meshes) EXPECT_FALSE(m.origin.ends_with(tag)) << m.origin;
    }
    EXPECT_EQ(flagged, 13u);
    // Observed: 161/173 object intros lie inside the terrain box; the rest are cinematic props
    // parked at (0, 0, -11542) and one trigger volume. Markers (object -6) are not counted.
    size_t inside = 0, objects = 0;
    for (const auto& in : u.intros) {
        bool in3 = true;
        for (int k = 0; k < 3; ++k) {
            ASSERT_TRUE(std::isfinite(in.position[k]) && std::isfinite(in.rotation[k])) << in.uniqueId;
            in3 = in3 && in.position[k] >= lo[k] - 500.f && in.position[k] <= hi[k] + 500.f;
        }
        if (in.objectId == formats::kMarkerObjectId) continue;
        ++objects;
        inside += in3;
    }
    EXPECT_GE(inside, objects * 9 / 10) << inside << "/" << objects;
}

TEST(RealData, LevelBallcourtStreamGroupsAndImfs) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto u = formats::parseUnit(cdc::parseDrm(*bf.read("pc-w\\l4_ballcourt.drm")));
    EXPECT_EQ(u.intros.size(), 483u);
    EXPECT_EQ(u.streamGroups.size(), 8u); // 10 groups, 2 without a stream DRM
    EXPECT_EQ(u.imfs.size(), 3293u);
    for (const auto& sg : u.streamGroups) EXPECT_TRUE(bf.read("pc-w\\streamgroups\\" + sg + ".drm")) << sg;
    for (const auto& p : u.imfs) {
        for (float f : p.matrix) ASSERT_TRUE(std::isfinite(f));
        EXPECT_FLOAT_EQ(p.matrix[15], 1.f);
    }
    // Editor objects hidden at birth (oflags 0x800000) are not placed; foliage carries blend state.
    const auto sc = formats::loadLevelScene(bf, "pc-w\\l4_ballcourt.drm");
    // State action 8 on the jaguar hides just the head until insertion.
    const auto calendar = formats::loadUberObject(cdc::parseDrm(*bf.read("pc-w\\ca_uo_calendar_b.drm")));
    ASSERT_TRUE(calendar);
    const auto& actions = calendar->sections.at(5).stateActions;
    auto mask = [&](size_t state) {
        for (const auto& a : actions.at(state))
            if (a.type == 8) return a.value;
        throw std::runtime_error("calendar draw group action missing");
    };
    ASSERT_EQ(mask(3), 2u);
    ASSERT_EQ(mask(4), 0u);
    auto drawn = [&](uint32_t hidden) {
        size_t indices = 0;
        for (const auto& m : sc.meshes)
            if (m.origin.ends_with(" @intro 5477 @section 5")) {
                auto part = m;
                if (scene::hideDrawGroups(part, hidden))
                    for (const auto& s : part.submeshes) indices += s.indexCount;
            }
        return indices;
    };
    EXPECT_GT(drawn(mask(3)), 0u);
    EXPECT_EQ(drawn(mask(4)), drawn(mask(3)) + 1932u);
    size_t blended = 0, alphaTested = 0, twoSided = 0;
    for (const auto& m : sc.meshes) {
        EXPECT_EQ(m.origin.find("triggervolume.drm"), std::string::npos) << m.origin;
        EXPECT_EQ(m.origin.find("cameraanchor_object.drm"), std::string::npos) << m.origin;
        for (const auto& s : m.submeshes) {
            blended += s.blend == scene::Blend::Alpha;
            alphaTested += s.alphaRef > 1;
            twoSided += s.doubleSided;
        }
    }
    EXPECT_GT(blended, 0u);
    EXPECT_GT(alphaTested, 0u);
    EXPECT_GT(twoSided, 0u);
}

TEST(RealData, UberObjectCommandsDecode) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    for (const auto& test : {std::pair{"ms_ani_tombdoor", 1u}, {"sa_uo_elevator_adrenaline", 1u}}) {
        const auto& [name, sections] = test;
        const auto data = formats::loadUberObject(cdc::parseDrm(*bf.read("pc-w\\" + std::string(name) + ".drm")));
        ASSERT_TRUE(data) << name;
        EXPECT_EQ(data->objectClass, 79);
        ASSERT_EQ(data->sections.size(), sections) << name;
        ASSERT_FALSE(data->commands.empty()) << name;
        std::fprintf(stderr, "%s: %zu sections, %zu commands\n", name, data->sections.size(), data->commands.size());
        for (const auto& command : data->commands) {
            std::fprintf(stderr, "  command %u:", command.id);
            for (const auto& target : command.targets)
                std::fprintf(stderr, " (%d,%u,%u)", target.section, target.type, target.payload);
            std::fprintf(stderr, "\n");
        }
    }
}

// Uber joints decode (formats::UberJoint / UberParam): the hallway ramps' prismatic joint between sections 2 and 0
// (model 1 marker 1), its watched ranges on section 0's 14 / 15 transitions; the entrance gate's cog link (ratio 0.5).
TEST(RealData, UberJointsDecode) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto ramps = formats::loadUberObject(cdc::parseDrm(*bf.read("pc-w\\ca_rb_hallway_ramps_b.drm")));
    ASSERT_TRUE(ramps);
    const auto& s0 = ramps->sections[0];
    const auto& t0 = s0.transitions[0];
    EXPECT_EQ(t0.trigger, 15u);
    ASSERT_GE(t0.joint, 0);
    ASSERT_GE(t0.range, 0);
    const auto& j = ramps->joints[size_t(t0.joint)];
    EXPECT_EQ(j.type, 2);
    EXPECT_EQ(j.bodyA, 2);
    EXPECT_EQ(j.bodyB, 0);
    EXPECT_EQ(j.model, 1);
    EXPECT_EQ(j.marker, 1);
    EXPECT_NEAR(ramps->params[size_t(t0.range)].a, -31.6056f, 1e-3f);
    const auto& state0 = s0.stateActions[0];
    ASSERT_EQ(state0.size(), 6u);
    EXPECT_EQ(state0[2].type, 12u);
    EXPECT_NEAR(ramps->params[size_t(state0[2].param)].a, -948.167f, 1e-3f);
    EXPECT_TRUE(ramps->params[size_t(state0[2].param)].flag);
    EXPECT_EQ(state0[5].type, 13u);
    EXPECT_NEAR(ramps->params[size_t(state0[5].param)].b, 395.07f, 1e-2f);
    const auto gate = formats::loadUberObject(cdc::parseDrm(*bf.read("pc-w\\ms_ani_entrance_gate.drm")));
    ASSERT_TRUE(gate);
    const auto link = std::find_if(gate->joints.begin(), gate->joints.end(), [](const auto& x) { return x.type == 11; });
    ASSERT_NE(link, gate->joints.end());
    EXPECT_FLOAT_EQ(link->ratio, 0.5f);
    EXPECT_EQ(gate->joints[size_t(link->link1)].type, 2);
    EXPECT_EQ(gate->joints[size_t(link->link2)].type, 0);
}

// Every unit's light records decode: counts of the install (LEVELS.md "Lights", 2026-10-18 survey).
TEST(RealData, UnitLightsAllUnits) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto list = bf.read("\\tr8\\pc-w\\unitlist.txt");
    ASSERT_TRUE(list);
    const std::string text(list->begin(), list->end());
    size_t units = 0, points = 0, spots = 0, suns = 0, cookies = 0, flicker = 0, shadow = 0, maxPerUnit = 0;
    for (size_t pos = text.find('\n') + 1; pos < text.size();) {
        const size_t nl = std::min(text.find('\n', pos), text.size());
        std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        const auto bytes = bf.read("pc-w\\" + line.substr(line.rfind('\\') + 1) + ".drm");
        if (!bytes) continue;
        ++units;
        const auto u = formats::parseUnit(cdc::parseDrm(*bytes));
        const auto& e = u.environment;
        suns += e.sun, cookies += e.sunCookie != 0;
        maxPerUnit = std::max(maxPerUnit, e.lights.size());
        for (const auto& l : e.lights) {
            (l.type ? spots : points)++;
            flicker += !l.flicker.empty(), shadow += l.shadow;
            EXPECT_GT(l.radius, 0.f) << line;
            for (float c : l.color) EXPECT_TRUE(std::isfinite(c) && c >= 0.f) << line;
            EXPECT_EQ(l.falloff.size(), 256u);
        }
    }
    std::printf("%zu units: %zu point + %zu spot lights (%zu flicker, %zu shadow), %zu suns (%zu cookies), max %zu per unit\n",
                units, points, spots, flicker, shadow, suns, cookies, maxPerUnit);
    EXPECT_EQ(points, 218u);
    EXPECT_EQ(spots, 342u);
    EXPECT_EQ(suns, 23u);
    EXPECT_EQ(maxPerUnit, 28u);
}

// Each unit's settings DTP (Level+0x70) names Lara's outfit object at +0x294 (tru.exe 0x5DE2B0 LEVEL_SelectPlayerOutfit); survey of all
// units 2026-10-28 in GAMEPLAY.md "Outfits": one outfit per chapter.
TEST(RealData, UnitOutfitObjects) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto list = bf.read("\\tr8\\pc-w\\objectlist.txt");
    ASSERT_TRUE(list);
    const auto names = formats::parseObjectList({reinterpret_cast<const char*>(list->data()), list->size()});
    for (const auto& [unit, outfit] : std::vector<std::pair<const char*, const char*>>{
             {"l3_main_bedroom", "lara_casual"},       {"l3_caverns_start", "lara_casual"}, {"l1_seatop", "lara_wetsuit_warm"},
             {"l1_ship_exterior", "lara_wetsuit_warm"}, {"l2_cliffclimb", "lara_jungle_a"},  {"l4_pool", "lara_jungle_heavy"},
             {"l5_startsnow", "lara_snow_heavy"},      {"l6_ship_exterior", "lara_jungle_b"}, {"l7_arctic_sea", "lara_wetsuit_cold"},
             {"l7_himalaya_end", "lara_wetsuit_cold"}}) {
        const auto bytes = bf.read(std::string("pc-w\\") + unit + ".drm");
        ASSERT_TRUE(bytes) << unit;
        const auto u = formats::parseUnit(cdc::parseDrm(*bytes));
        ASSERT_TRUE(names.count(u.playerObjectId)) << unit;
        EXPECT_EQ(names.at(u.playerObjectId), outfit) << unit;
    }
}

// Every outfit's skinned meshes with Thor's gear hidden (draw groups 10-12, script::Runtime's default mask): each mesh
// left has primgroups, and each primgroup a real texture and material whose textures are in the DRM. lara_jungle_heavy's
// group-11 gauntlet is a mesh of its own; kept with no primgroups it was drawn whole and untextured: a white hand.
TEST(RealData, LaraOutfitsDrawTextured) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    int dropped = 0;
    for (const char* outfit : {"lara", "lara_casual", "lara_wetsuit_warm", "lara_jungle_a", "lara_jungle_heavy",
                               "lara_snow_heavy", "lara_jungle_b", "lara_wetsuit_cold"}) {
        auto sc = formats::loadDrmScene(bf, std::string("pc-w\\") + outfit + ".drm");
        std::set<uint32_t> textures;
        for (const auto& t : sc.textures) textures.insert(t.id);
        size_t drawn = 0;
        for (auto& m : sc.meshes) {
            if (m.skeleton < 0) continue;
            if (!scene::hideDrawGroups(m, 0x7u << 9)) {
                dropped += std::string_view(outfit) == "lara_jungle_heavy";
                continue;
            }
            ASSERT_FALSE(m.submeshes.empty()) << outfit;
            for (const auto& s : m.submeshes) {
                ++drawn;
                EXPECT_TRUE(textures.contains(s.textureId)) << outfit << " texture " << s.textureId;
                const auto mat = std::find_if(sc.materials.begin(), sc.materials.end(),
                                              [&](const scene::Material& x) { return x.id == s.materialId; });
                ASSERT_NE(mat, sc.materials.end()) << outfit << " material " << s.materialId;
                EXPECT_NE(mat->pixelShader, 0u) << outfit << " material " << s.materialId;
                for (const auto& smp : mat->samplers)
                    EXPECT_TRUE(textures.contains(smp.textureId)) << outfit << " material " << s.materialId << " s" << int(smp.reg);
            }
        }
        EXPECT_GT(drawn, 20u) << outfit;
    }
    EXPECT_EQ(dropped, 1);
}

// tru.exe's LCG (0x48CA30 AnimGraph_RandomRange, DAT_00A038E0 from 0) and the anim graph transition draws (docs/formats/ANIMGRAPH.md).
TEST(AnimGraph, LcgAndTransitionPicks) {
    uint32_t seed = 0;
    EXPECT_EQ(formats::graphRandom(seed, 1), 0.0);
    EXPECT_EQ(seed, 0x3039u);
    EXPECT_NEAR(formats::graphRandom(seed, 1), 21468 / 32767.0, 1e-9);
    EXPECT_EQ(seed, 0xD3DC167Eu);
    EXPECT_NEAR(formats::graphRandom(seed, 2), 2 * 9988 / 32767.0, 1e-9);
    EXPECT_EQ(seed, 0xA70427DFu);

    formats::AnimGraph g;
    const auto tr = [&](uint32_t mask, float after, std::vector<uint32_t> events = {}, float window = 0) {
        formats::AnimGraphTransition t;
        t.index = int16_t(g.transitions.size()), t.mask = mask, t.after = after, t.events = std::move(events), t.window = window;
        g.transitions.push_back(t);
        return uint32_t(g.transitions.size() - 1);
    };
    g.states.resize(3);
    // state 0, as sh_ei_combat_crate_*: a hit of damage class 13 or 4 starts 0; the timer one waits 30 frames
    g.states[0].out = {tr(0x800, 0.1f, {13, 4}), tr(0x8000, 30), tr(0x4000, 10, {}, 15)};
    seed = 0;
    EXPECT_EQ(g.pickHit(0, 13, 5, 0, seed), 0);
    EXPECT_EQ(g.pickHit(0, 4, 5, 0, seed), 0);
    EXPECT_EQ(g.pickHit(0, 2, 5, 0, seed), -1) << "a damage class it does not list";
    EXPECT_EQ(g.pickHit(0, 13, 0.05f, 0, seed), -1) << "below the threshold";
    EXPECT_EQ(g.pick(0, 0x800, 5, 0, seed), -1) << "event-gated: only hits start it";
    EXPECT_EQ(g.pick(0, 0x8000, 29, 29, seed), -1);
    EXPECT_EQ(g.pick(0, 0x8000, 30, 30, seed), 1);
    EXPECT_EQ(g.pick(0, 0x4000, 3, 14, seed), -1);
    EXPECT_EQ(g.pick(0, 0x4000, 3, 16, seed), 2) << "the window: the running total reached 15";
    EXPECT_EQ(seed, 0u) << "one eligible transition draws nothing";
    // state 1: three on one mask; each reached one replaces the pick with probability 1 / (count so far)
    g.states[1].out = {tr(0x10, 0), tr(0x10, 0), tr(0x10, 0)};
    EXPECT_EQ(g.pick(1, 0x10, 1, 0, seed), 4); // draws 0 * 2 <= 1 (takes the second), 0.655 * 3 > 1
    EXPECT_EQ(seed, 0xD3DC167Eu);
    EXPECT_EQ(g.pickAny(1, 0x10, seed), 4); // 0.305 * 2 < 1, 0.675 * 3 >= 1
    EXPECT_EQ(seed, 0xD6651C2Cu);
    // state 2: Lara's use; the nearest (after 0 counts 0.1), ties drawn, farther than 0.1 starts nothing
    g.states[2].out = {tr(0x1, 0), tr(0x1, 0), tr(0x1, 5)};
    seed = 0;
    EXPECT_EQ(g.pickUse(2, 0x1, 0, seed), 7); // tie: 0 * 2 < 1 takes the second
    g.states[2].out = {8};
    EXPECT_EQ(g.pickUse(2, 0x1, 0, seed), -1);
    EXPECT_EQ(g.pickUse(2, 0x1, 5.05f, seed), 8);
}

// ANIMGRAPH.md "Validation": loadAnimGraph on a synthetic class-6 record (one state, one transition back to it);
// pointers outside the record lists, missing or overlong lists, null transitions and reads past ObjectBase throw.
TEST(AnimGraph, RejectsMalformedRecords) {
    std::vector<uint8_t> object(12), ob(0x140);
    set32(object, 0, 10);
    const auto objRel = relocs({}, {}, {{0, uint32_t(cdc::SectionType::DtpData)}});
    ob[0x12] = 6, ob[0x14] = 0x0B, ob[0x15] = 0xB0; // record at 0x10: class 6, tag 0xB00B
    ob[0x80] = 0x14, ob[0x81] = 0x27;               // state 0x2714 at 0x80
    set32(ob, 0x80 + 0x14, 1);                      // one outgoing transition, list at +0x18
    ob[0xB0] = 0x76, ob[0xB1] = 0x27;               // transition 0x2776 at 0xB0, target +0x14, events +0x1C/+0x20
    // record +0x30 / +0x34 -> holders -> first state / transition; state list -> transition; transition -> state
    std::map<uint32_t, uint32_t> ptr{{0xC8, 0x10}, {0x40, 0x60}, {0x44, 0x64}, {0x60, 0x80}, {0x64, 0xB0},
                                     {0x98, 0x100}, {0x100, 0xB0}, {0xC4, 0x80}};
    std::vector<uint8_t> obRel;
    const auto load = [&] {
        obRel = relocs({ptr.begin(), ptr.end()});
        cdc::Drm d;
        d.sections = {section(cdc::SectionType::Object, 572, object, objRel), section(cdc::SectionType::DtpData, 10, ob, obRel)};
        return formats::loadAnimGraph(d);
    };
    const auto g = load();
    ASSERT_TRUE(g);
    ASSERT_EQ(g->states.size(), 1u);
    ASSERT_EQ(g->transitions.size(), 1u);
    EXPECT_EQ(g->states[0].out, (std::vector<uint32_t>{0}));
    EXPECT_EQ(g->transitions[0].target, 0);

    const auto throwsWith = [&](auto&& change, auto&& restore, const char* what) {
        change();
        EXPECT_THROW(load(), cdc::FormatError) << what;
        restore();
        EXPECT_NO_THROW(load()) << what << " (restored)";
    };
    throwsWith([&] { ptr[0xC4] = 0x90; }, [&] { ptr[0xC4] = 0x80; }, "transition target outside the states");
    throwsWith([&] { ptr[0x100] = 0x90; }, [&] { ptr[0x100] = 0xB0; }, "state list entry outside the transitions");
    throwsWith([&] { ptr.erase(0x100); }, [&] { ptr[0x100] = 0xB0; }, "null transition");
    throwsWith([&] { ptr.erase(0x98); }, [&] { ptr[0x98] = 0x100; }, "transition list missing");
    throwsWith([&] { set32(ob, 0x94, 65); }, [&] { set32(ob, 0x94, 1); }, "transition list longer than 64");
    throwsWith([&] { set32(ob, 0xCC, 1); }, [&] { set32(ob, 0xCC, 0); }, "event list missing");
    throwsWith([&] { set32(ob, 0xCC, 65), ptr[0xD0] = 0x120; }, [&] { set32(ob, 0xCC, 0), ptr.erase(0xD0); }, "event list longer than 64");
    throwsWith([&] { set32(ob, 0xCC, 9), ptr[0xD0] = 0x130; }, [&] { set32(ob, 0xCC, 0), ptr.erase(0xD0); }, "event list past ObjectBase");
    set32(ob, 0xCC, 1), ptr[0xD0] = 0x130, set32(ob, 0x130, 13);
    ASSERT_TRUE(load());
    EXPECT_EQ(load()->transitions[0].events, (std::vector<uint32_t>{13}));
    ob[0x12] = 5;
    EXPECT_FALSE(load()) << "not physical class 6: no graph";
}

// Uber objects draw every section's model (UberObjectComposite 0x4D7D50 UberObjectComposite_ctor hides the intro's own instance; 0x4D3DA0 UberObject_CreateSectionInstances makes
// one instance per section with its record +0x18 model, LEVELS.md "Uber sections"): the horizontal poles' bars
// (sa_ei_hpole_b model 1, no joint) are drawn; sa_uo_naga_statue, without a section on model 0, draws no model 0.
TEST(RealData, LevelUberSectionModels) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    auto count = [](const scene::SceneData& sc, int32_t uid) {
        const std::string intro = " @intro " + std::to_string(uid);
        std::set<int> sections;
        size_t own = 0;
        for (const auto& m : sc.meshes) {
            const auto at = m.origin.find(intro);
            if (at == std::string::npos) continue;
            const auto rest = m.origin.substr(at + intro.size());
            if (!rest.empty() && rest[0] != ' ') continue; // another uid with this prefix
            if (const auto sec = rest.find(" @section "); sec != std::string::npos) sections.insert(std::atoi(rest.c_str() + sec + 10));
            else ++own;
        }
        return std::pair{own, sections};
    };
    auto sectionMeshes = [](const scene::SceneData& sc) {
        size_t n = 0;
        for (const auto& m : sc.meshes) n += m.origin.find(" @section ") != std::string::npos;
        return n;
    };
    const auto puzzle = formats::loadLevelScene(bf, "pc-w\\l2_puzzleroom.drm");
    const auto [poleOwn, poleSections] = count(puzzle, 2829); // sa_ei_hpole_b: s0 model 0, s1 model 1 (the bar)
    EXPECT_GT(poleOwn, 0u);
    EXPECT_EQ(poleSections, (std::set<int>{1}));
    // sa_uo_shiva_left_scale: s0 model 0 and s2 model 2 ride joints, s1 / s3 (models 1 / 3) do not
    const auto [scaleOwn, scaleSections] = count(puzzle, 2066);
    EXPECT_GT(scaleOwn, 0u);
    EXPECT_EQ(scaleSections, (std::set<int>{1, 2, 3}));
    EXPECT_EQ(sectionMeshes(puzzle), 16u);
    const auto shrine = formats::loadLevelScene(bf, "pc-w\\l2_shrineroom.drm");
    const auto [nagaOwn, nagaSections] = count(shrine, 2794); // sections on models 1..5, none on model 0
    EXPECT_EQ(nagaOwn, 0u);
    EXPECT_EQ(nagaSections, (std::set<int>{0, 1, 2, 3, 4}));
}

// Uber section anim references (docs/formats/SCRIPTS.md "Section animations"), every objectlist object: transitions'
// +0x28/+0x2A and actions 2 / 3 {u16 kind, u16 index}. Kind 0 indexes the animation list, kind 1 the object's patterns
// (anim::animPatterns); every reference resolves. Survey 2026-11-07: 110 objects, 357 kind-0 and 91 kind-1 references.
TEST(RealData, UberSectionAnimReferences) {
    const char* g = gameDir();
    if (!g) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(g);
    const auto lb = bf.read("\\tr8\\pc-w\\objectlist.txt");
    ASSERT_TRUE(lb);
    size_t objects = 0, kinds[2] = {0, 0};
    for (const auto& [id, name] : formats::parseObjectList({reinterpret_cast<const char*>(lb->data()), lb->size()})) {
        auto bytes = bf.read("pc-w\\" + name + ".drm");
        if (!bytes) continue;
        cdc::Drm drm;
        std::optional<formats::UberObjectData> u;
        try { drm = cdc::parseDrm(std::move(*bytes)); u = formats::loadUberObject(drm); } catch (const cdc::FormatError&) { continue; }
        if (!u) continue;
        const auto list = anim::animList(drm);
        const auto patterns = anim::animPatterns(drm);
        bool any = false;
        const auto check = [&](uint32_t kind, uint32_t index) {
            any = true;
            ASSERT_LT(kind, 2u) << name;
            ++kinds[kind];
            if (kind == 0) {
                EXPECT_LT(index, list.size()) << name;
                return;
            }
            ASSERT_LT(index, patterns.size()) << name;
            ASSERT_EQ(patterns[index].anims.size(), 1u) << name;
            EXPECT_LT(patterns[index].anims[0], list.size()) << name;
        };
        for (const auto& s : u->sections) {
            for (const auto& t : s.transitions)
                if (t.anim >= 0) check(t.animKind, uint32_t(t.anim));
            for (const auto& actions : s.stateActions)
                for (const auto& a : actions)
                    if ((a.type == 2 || a.type == 3) && a.value >> 16 != 0xFFFF) check(a.value & 0xFFFF, a.value >> 16);
        }
        objects += any;
        if (name == "ms_ani_tentacle_gearr") { // pattern 5: tentacle_retreated_gears_succeed at rate 0x514 / 4096
            ASSERT_GE(patterns.size(), 6u);
            EXPECT_EQ(patterns[5].anims[0], 5u);
            EXPECT_NEAR(patterns[5].rate, 1300.0f / 4096.0f, 1e-6f);
        }
    }
    EXPECT_EQ(objects, 110u);
    EXPECT_EQ(kinds[0], 357u);
    EXPECT_EQ(kinds[1], 91u);
}
