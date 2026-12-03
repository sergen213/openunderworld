// Project meshes (formats/ProjectMesh.hpp): the file, the override field, and their scene / collision use.
#include "formats/Formats.hpp"
#include "formats/Overrides.hpp"
#include "formats/ProjectMesh.hpp"
#include "game/Game.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unistd.h>

using namespace ou;
namespace fs = std::filesystem;

namespace {

fs::path scratch(const std::string& name) {
    const fs::path d = fs::temp_directory_path() / ("ou_project_mesh_" + std::to_string(::getpid()));
    fs::create_directories(d);
    return d / name;
}

// A `size`-wide square at z 0 facing +Z, two triangles, one 3x2 texture.
formats::ProjectMesh square(float size) {
    formats::ProjectMesh m;
    const float h = size / 2;
    for (const auto [x, y] : {std::pair(-h, -h), std::pair(h, -h), std::pair(h, h), std::pair(-h, h)}) {
        scene::Vertex v{};
        v.position[0] = x, v.position[1] = y, v.normal[2] = 1, v.uv[0] = x > 0, v.uv[1] = y > 0, v.tangent[0] = 1;
        m.mesh.vertices.push_back(v);
    }
    m.mesh.indices = {0, 1, 2, 0, 2, 3};
    scene::TextureData t;
    t.id = 7;
    t.mips.push_back({3, 2, std::vector<uint8_t>(24)});
    for (size_t i = 0; i < 24; ++i) t.mips[0].data[i] = uint8_t(i * 10);
    m.textures.push_back(t);
    scene::SubMesh s;
    s.indexCount = 6, s.textureId = 7, s.doubleSided = true;
    m.mesh.submeshes.push_back(s);
    return m;
}

const char* gameDir() { return std::getenv("OU_GAME_DIR"); }
struct ClearOverrides {
    ~ClearOverrides() { formats::clearUnitOverrides(); }
};

} // namespace

TEST(ProjectMesh, RoundTrip) {
    const auto in = square(100);
    const fs::path p = scratch("square.oumesh");
    formats::writeProjectMesh(p, in);
    const auto out = formats::readProjectMesh(p);
    ASSERT_EQ(out.mesh.vertices.size(), 4u);
    EXPECT_EQ(std::memcmp(out.mesh.vertices.data(), in.mesh.vertices.data(), 4 * sizeof(scene::Vertex)), 0);
    EXPECT_EQ(out.mesh.indices, in.mesh.indices);
    ASSERT_EQ(out.textures.size(), 1u);
    const auto& t = out.textures[0];
    EXPECT_TRUE(t.id & formats::kProjectTextureBit);
    EXPECT_EQ(formats::readProjectMesh(p).textures[0].id, t.id) << "stable per path";
    EXPECT_EQ(t.mips[0].data, in.textures[0].mips[0].data);
    ASSERT_EQ(t.mips.size(), 2u) << "3x2, then 1x1";
    EXPECT_EQ(t.mips[1].width, 1u);
    EXPECT_EQ(t.mips[1].data[0], uint8_t((0 + 40 + 120 + 160 + 2) / 4)) << "box filter of texels (0,0) (1,0) (0,1) (1,1), red";
    ASSERT_EQ(out.mesh.submeshes.size(), 1u);
    EXPECT_EQ(out.mesh.submeshes[0].textureId, t.id);
    EXPECT_TRUE(out.mesh.submeshes[0].doubleSided);
}

TEST(ProjectMesh, RejectsBadFiles) {
    const fs::path p = scratch("bad.oumesh");
    formats::writeProjectMesh(p, square(10));
    fs::resize_file(p, fs::file_size(p) - 5);
    EXPECT_THROW(formats::readProjectMesh(p), cdc::FormatError);
    { std::ofstream(p, std::ios::trunc) << "not a mesh"; }
    EXPECT_THROW(formats::readProjectMesh(p), cdc::FormatError);
    auto m = square(10);
    m.mesh.submeshes[0].textureId = 99;
    EXPECT_THROW(formats::writeProjectMesh(p, m), cdc::FormatError) << "a texture not in the file";
}

TEST(ProjectMesh, OverrideJsonAndApply) {
    formats::UnitOverrides o;
    formats::ProjectMeshPlacement a;
    a.uid = 3, a.asset = "generated/meshes/rock.oumesh", a.position = {1, 2, 3}, a.rotation = {0, 0, 1.5f}, a.scale = {2, 2, 2}, a.collide = true;
    o.meshes = {a};
    const auto [unit, back] = formats::overridesFromJson(formats::overridesToJson("l4_pool", o));
    EXPECT_EQ(unit, "l4_pool");
    EXPECT_TRUE(back == o);
    EXPECT_FALSE(back.empty());

    formats::Unit u;
    auto dup = o;
    dup.meshes.push_back(a);
    const auto skipped = formats::applyOverrides(u, dup);
    ASSERT_EQ(u.projectMeshes.size(), 1u);
    EXPECT_EQ(u.projectMeshes[0], a);
    EXPECT_EQ(skipped.size(), 1u) << "the duplicate uid";

    // loadOverrides resolves a relative asset against the project root (the directory above levels/)
    const fs::path levels = scratch("project") / "levels";
    fs::create_directories(levels);
    { std::ofstream(levels / "l4_pool.json") << formats::overridesToJson("l4_pool", o); }
    const auto loaded = formats::loadOverrides(levels);
    EXPECT_EQ(fs::path(loaded.at("l4_pool").meshes.at(0).asset), (levels.parent_path() / a.asset).lexically_normal());
}

TEST(ProjectMeshReal, DrawnAndCollidingInItsUnit) {
    if (!gameDir()) GTEST_SKIP() << "OU_GAME_DIR not set";
    const cdc::BigfileSet bf(gameDir());
    const ClearOverrides clear;
    const fs::path p = scratch("floor.oumesh");
    formats::writeProjectMesh(p, square(400));
    // High above the unit's first intro: nothing of the level is there.
    const auto drm = cdc::parseDrm(*bf.read("pc-w\\l2_cliffclimb.drm"));
    const auto& first = formats::parseOriginalUnit(drm).intros.at(0);
    const glm::vec3 at(first.position[0], first.position[1], first.position[2] + 20000);
    formats::ProjectMeshPlacement pl;
    pl.uid = 1, pl.asset = p.string(), pl.position = {at.x, at.y, at.z}, pl.scale = {2, 2, 2}, pl.collide = true;
    formats::UnitOverrides o;
    o.meshes = {pl};

    const auto down = [&](const game::UnitData& u) { return u.col.raycast(at + glm::vec3(100, 100, 500), {0, 0, -1}, 1000); };
    EXPECT_FALSE(down(game::loadUnitData(bf, "l2_cliffclimb"))) << "no set: nothing there";

    formats::setUnitOverrides(bf, {{"l2_cliffclimb", o}});
    const auto sc = formats::loadLevelScene(bf, "pc-w\\l2_cliffclimb.drm");
    const auto mesh = std::ranges::find_if(sc.meshes, [](const scene::MeshData& m) { return m.origin.ends_with(" @project 1"); });
    ASSERT_NE(mesh, sc.meshes.end());
    EXPECT_FLOAT_EQ(mesh->transform[0], 2.f);
    EXPECT_FLOAT_EQ(mesh->transform[14], at.z);
    EXPECT_TRUE(std::ranges::any_of(sc.textures, [&](const scene::TextureData& t) { return t.id == mesh->submeshes.at(0).textureId; }));

    const auto hit = down(game::loadUnitData(bf, "l2_cliffclimb"));
    ASSERT_TRUE(hit) << "collide: the square is solid";
    EXPECT_NEAR(hit->point.z, at.z, 0.5f);

    o.meshes[0].collide = false; // drawn, not solid
    formats::setUnitOverrides(bf, {{"l2_cliffclimb", o}});
    EXPECT_FALSE(down(game::loadUnitData(bf, "l2_cliffclimb")));
}
