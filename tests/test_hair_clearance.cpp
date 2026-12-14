#include "cdc/Cdc.hpp"
#include "hair/LaraBraid.hpp"
#include "hair/RefSolver.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <gtest/gtest.h>

#include <cstdlib>

using namespace ou::hair;

// Segment lengths can remain correct while the free end whips around the torso.
// Measure tip motion in body space, not travel through the world.
TEST(HairGroomLara, SteadyGaitDoesNotLaunchTheTail)
{
    const char* dir = std::getenv("OU_GAME_DIR");
    if (!dir) GTEST_SKIP() << "OU_GAME_DIR not set";
    const ou::cdc::BigfileSet bf(dir);
    const auto src = loadLaraHairSource(bf, "lara_casual");
    auto groom = generateLaraGroom(src);
    auto& tail = groom.groups[1];
    for (bool braid : {false, true}) {
        if (braid) tail = buildLaraBraid(src, groom.colliders, 1);
        SCOPED_TRACE(tail.name);
        // Guides solve independently; sample the leading guides of the drawn prefix.
        constexpr unsigned count = 8;
        ASSERT_GE(tail.guideCount(), count);
        tail.restPositions.resize(count * tail.pointsPerStrand);
        tail.influenceCount.resize(count);
        tail.influenceBone.resize(count * kMaxInfluences);
        tail.influenceWeight.resize(count * kMaxInfluences);
        tail.followRootOffsets.resize(count * tail.followPerGuide);
        for (float speed : {350.0f, 1200.0f}) {
            SCOPED_TRACE(speed);
            RefSolver solver;
            ASSERT_TRUE(solver.init(groom, 1, {}));
            std::vector<glm::mat4> bones(src.boneBind.size());
            glm::vec3 previous[count]{};
            float peak = 0;
            for (int frame = 0; frame < 144; ++frame) {
                const float t = float(frame) / 60;
                const glm::vec3 travel(0, -speed * t, 4 * std::sin(22 * t));
                std::fill(bones.begin(), bones.end(), glm::translate(glm::mat4(1), travel));
                solver.step(1.0f / 60, bones, {});
                for (unsigned i = 0; i < count; ++i) {
                    const auto tip = glm::vec3(solver.positions()[(i + 1) * tail.pointsPerStrand - 1]) - travel;
                    if (frame >= 32) peak = std::max(peak, glm::distance(tip, previous[i]));
                    previous[i] = tip;
                }
            }
            EXPECT_LT(peak, speed / 60 * 0.5f);
        }
    }
}

TEST(HairGroomLara, BraidFollowsThroughAfterATurnAndSettles)
{
    const char* dir = std::getenv("OU_GAME_DIR");
    if (!dir) GTEST_SKIP() << "OU_GAME_DIR not set";
    const ou::cdc::BigfileSet bf(dir);
    const auto src = loadLaraHairSource(bf, "lara_casual");
    const auto groom = generateLaraBraidGroom(src);
    RefSolver solver;
    ASSERT_TRUE(solver.init(groom, 1, {}));
    std::vector<glm::mat4> bones(src.boneBind.size());
    glm::vec3 rest{}, stopped{}, tip{};
    for (int frame = 0; frame <= 144; ++frame) {
        const float yaw = glm::smoothstep(32.0f, 49.0f, float(frame)) * glm::radians(90.0f);
        const auto pose = glm::rotate(glm::mat4(1), yaw, glm::vec3(0, 0, 1));
        std::fill(bones.begin(), bones.end(), pose);
        solver.step(1.0f / 60, bones, {});
        const auto local = [&](size_t i) {
            return glm::vec3(glm::inverse(pose) * glm::vec4(glm::vec3(solver.positions()[i]), 1));
        };
        ASSERT_LT(glm::distance(local(0), glm::vec3(solver.rest()[0])), 0.01f);
        tip = local(solver.pointsPerStrand() - 1);
        if (frame == 32) rest = tip;
        if (frame == 49) {
            stopped = tip;
            EXPECT_GT(stopped.x - rest.x, 10.0f) << "the tip should trail the turn";
        }
        if (frame == 70) EXPECT_GT(glm::distance(tip, stopped), 8.0f) << "the tip should keep moving after the head stops";
    }
    EXPECT_LT(glm::distance(tip, rest), 3.0f) << "the braid should settle back to its resting side";
}

TEST(HairGroomLara, BothTailsFallCloseToTheBackBelowRaisedAccessories)
{
    const char* dir = std::getenv("OU_GAME_DIR");
    if (!dir) GTEST_SKIP() << "OU_GAME_DIR not set";
    const ou::cdc::BigfileSet bf(dir);
    const auto src = loadLaraHairSource(bf, "lara_snow_heavy");
    const auto groom = generateLaraGroom(src);
    const auto braid = buildLaraBraid(src, groom.colliders, 1);
    // +Y is backwards. The pack reaches y ~57 at mid-back, not all the way
    // up to the band. Check the path into contact as well as the contact itself.
    for (const Group* tail : {&groom.groups[1], &braid}) {
        SCOPED_TRACE(tail->name);
        auto checkBand = [&](float bottom, float top, float inside, float maxCentre) {
            SCOPED_TRACE(bottom);
            double sum = 0;
            size_t count = 0;
            for (const auto& p : tail->restPositions) {
                if (p.z < bottom || p.z > top) continue;
                ASSERT_GT(p.y, inside) << "guide tucked into the back at z=" << p.z;
                ASSERT_LT(p.y, 74.0f) << "guide flared over the gear at z=" << p.z;
                sum += p.y;
                ++count;
            }
            ASSERT_GT(count, 0u);
            EXPECT_LT(sum / double(count), maxCentre);
        };
        checkBand(450, 470, 25, 62); // below the band, already dropping along the neck
        checkBand(425, 440, 31, 65); // outside the shoulders
        checkBand(395, 410, 50, 65); // pack surface plus at most a bundle half-depth
    }
}
