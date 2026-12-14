#include "hair/RefSolver.hpp"
#include "hair_groom_fixture.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

namespace ou::hair {
namespace {
constexpr float kStep = 1.0f / 120.0f;

void move(RefSolver& solver, float dt, glm::mat4 pose)
{
    glm::mat4 bones[] = {pose, pose};
    solver.step(dt, bones, {});
}

TEST(HairMotion, ShockCarriesTheBindShapeExactlyOnce)
{
    Groom groom = test::makeTestGroom(1, 0, true);
    groom.colliders.clear();
    auto& sim = groom.groups[0].sim;
    sim.gravity = 0;
    sim.globalRange = 1;
    sim.globalStiffness = 0.55f;
    RefSolver solver;
    ASSERT_TRUE(solver.init(groom, 0, {}));
    move(solver, 0, glm::mat4(1));
    const auto pose = glm::rotate(glm::translate(glm::mat4(1), glm::vec3(16, -6, 3)), 0.3f, glm::vec3(0, 0, 1));
    move(solver, kStep, pose);
    for (size_t i = 0; i < solver.positions().size(); ++i) {
        const glm::vec3 expected(pose * glm::vec4(glm::vec3(solver.rest()[i]), 1));
        EXPECT_LT(glm::length(glm::vec3(solver.positions()[i]) - expected), 0.001f);
        EXPECT_LT(glm::length(glm::vec3(solver.prevPositions()[i]) - expected), 0.001f);
    }
}

TEST(HairMotion, PitchAboutStationaryHeadKeepsItsPivotBetweenFrames)
{
    Groom groom = test::makeTestGroom(1, 0, true);
    auto& strand = groom.groups.front();
    const glm::vec3 pivot(0, 0, 450);
    for (auto& p : strand.restPositions) p.z = pivot.z;
    strand.sim.gravity = 0;
    strand.sim.vspCoeff = 1;
    groom.colliders.resize(1);
    groom.colliders.front().p0 = pivot;
    const glm::vec3 origin(35000, -35000, 11000);
    auto pitch = [&](float angle) {
        auto pose = glm::rotate(glm::translate(glm::mat4(1), origin + pivot), angle, glm::vec3(1, 0, 0));
        return glm::translate(pose, -pivot);
    };
    RefSolver solver;
    RefSolver::Options opt;
    opt.sdf = true;
    ASSERT_TRUE(solver.init(groom, 0, opt));
    move(solver, 0, pitch(0));
    move(solver, 2 * kStep, pitch(1.6f));
    const glm::vec3 halfway(pitch(0.8f) * glm::vec4(glm::vec3(solver.rest()[0]), 1));
    EXPECT_LT(glm::length(glm::vec3(solver.lastPositions()[0]) - halfway), 0.02f);
    // Leave the last simulated pose halfway through the return: capsules and the SDF must agree with it.
    move(solver, kStep * 0.5f, pitch(1.6f));
    move(solver, kStep, pitch(0));
    EXPECT_LT(glm::length(glm::vec3(solver.capsules()[0].a) - (origin + pivot)), 0.02f);
    for (size_t i = 0; i < solver.positions().size(); ++i) {
        const glm::vec3 expected(pitch(0.8f) * glm::vec4(glm::vec3(solver.rest()[i]), 1));
        EXPECT_LT(glm::length(glm::vec3(solver.positions()[i]) - expected), 0.1f);
    }
}

TEST(HairMotion, FastTurnAboutPinnedPointCarriesTheWholeStrand)
{
    Groom groom = test::makeTestGroom(1, 0, true);
    groom.colliders.clear();
    auto& strand = groom.groups.front();
    strand.sim.gravity = 0;
    const glm::vec3 pivot(strand.restPositions[1]);
    const auto turn = glm::translate(glm::rotate(glm::translate(glm::mat4(1), pivot), 1.2f, glm::vec3(0, 0, 1)), -pivot);
    RefSolver solver;
    ASSERT_TRUE(solver.init(groom, 0, {}));
    move(solver, 0, glm::mat4(1));
    move(solver, kStep, turn);
    const glm::vec3 tip(turn * glm::vec4(glm::vec3(solver.rest().back()), 1));
    EXPECT_LT(glm::length(glm::vec3(solver.positions().back()) - tip), 0.001f);
    EXPECT_LT(glm::length(glm::vec3(solver.prevPositions().back()) - tip), 0.001f);
}

TEST(HairMotion, MovingSphereCannotStretchHairAwayFromAnEmbeddedPin)
{
    Groom groom = test::makeTestGroom(1, 0, true);
    auto& strand = groom.groups.front();
    strand.influenceCount[0] = 1;
    strand.influenceWeight[0] = 1;
    strand.sim.gravity = 0;
    groom.colliders.resize(1);
    auto& sphere = groom.colliders.front();
    sphere.bone = 0;
    sphere.radius = 12;
    sphere.p0 = glm::vec3(strand.restPositions[1]) + glm::vec3(0, 16, 0);
    glm::mat4 bones[] = {glm::translate(glm::mat4(1), glm::vec3(0, -16, 0)), glm::mat4(1)};
    for (bool sdf : {false, true}) {
        RefSolver solver;
        RefSolver::Options opt;
        opt.sdf = sdf;
        ASSERT_TRUE(solver.init(groom, 0, opt));
        move(solver, 0, glm::mat4(1));
        solver.step(kStep, bones, {});
        for (uint32_t i = 2; i < solver.pointsPerStrand(); ++i) {
            const float len = glm::length(glm::vec3(solver.positions()[i] - solver.positions()[i - 1]));
            EXPECT_LE(len, (1 + opt.maxStretch) * solver.restLength(0, i - 1) + 0.001f);
        }
    }
}

TEST(HairMotion, DroppingTimeDoesNotDropRootMotion)
{
    RefSolver solver;
    ASSERT_TRUE(solver.init(test::makeTestGroom(1, 0), 0, {}));
    move(solver, 0, glm::mat4(1));
    move(solver, kStep * 0.5f, glm::mat4(1));
    const glm::vec3 delta(96, 0, 0);
    move(solver, 0.2f, glm::translate(glm::mat4(1), delta));
    EXPECT_LT(glm::length(glm::vec3(solver.positions()[0] - solver.rest()[0]) - delta), 0.001f);
}

TEST(HairMotion, MovingContactDoesNotLaunchARestingTip)
{
    Groom groom = test::makeTestGroom(1, 0, true);
    auto& strand = groom.groups[0];
    strand.influenceCount[0] = 1;
    strand.influenceWeight[0] = 1; // bone 1 holds the hair still, bone 0 moves the sphere
    strand.sim.gravity = strand.sim.localStiffness = strand.sim.globalStiffness = strand.sim.collisionMargin = 0;
    strand.sim.lengthIterations = 0;
    const glm::vec3 tip(strand.restPositions.back());
    groom.colliders.resize(1);
    auto& sphere = groom.colliders.front();
    sphere.bone = 0;
    sphere.p0 = tip - glm::vec3(0, 0, 4.5f);
    sphere.radius = 4;
    RefSolver solver;
    ASSERT_TRUE(solver.init(groom, 0, {}));
    move(solver, 0, glm::mat4(1));
    glm::mat4 bones[] = {glm::translate(glm::mat4(1), glm::vec3(0, 0, 1)), glm::mat4(1)};
    solver.step(kStep, bones, {});
    EXPECT_NEAR(solver.positions().back().z, tip.z + 0.5f, 0.001f);
    solver.step(kStep, bones, {});
    EXPECT_NEAR(solver.positions().back().z, tip.z + 0.5f, 0.001f);
}

TEST(HairMotion, FractionalFrameDoesNotAdvanceTheCollisionField)
{
    Groom groom = test::makeTestGroom(1, 0, true);
    RefSolver::Options opt;
    opt.sdf = true;
    RefSolver a, b;
    ASSERT_TRUE(a.init(groom, 0, opt));
    ASSERT_TRUE(b.init(groom, 0, opt));
    move(a, 0, glm::mat4(1));
    move(b, 0, glm::mat4(1));
    move(a, kStep, glm::translate(glm::mat4(1), glm::vec3(0, -24, 0)));
    move(b, 1.5f * kStep, glm::translate(glm::mat4(1), glm::vec3(0, -36, 0)));
    for (size_t i = 0; i < a.positions().size(); ++i)
        EXPECT_LT(glm::length(glm::vec3(a.positions()[i] - b.positions()[i])), 0.001f);
}
} // namespace
} // namespace ou::hair
