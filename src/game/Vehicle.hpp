// Lara's motorcycle (objectlist `motorcycle`, tru.exe classes Bike : Vehicle, VehicleCamera): data types; the
// World side (mount / ride / dismount, terrain following, ramming, saves) is in Vehicle.cpp. Evidence, numbers and
// what is inferred: docs/GAMEPLAY.md "Motorcycle".
#pragma once

#include "anim/Anim.hpp"
#include "cdc/Cdc.hpp"
#include "physics/Physics.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ou::game {

// A `motorcycle` intro: unit frame; yaw = heading (intro rot.z - 90 degrees, as findSpawn).
struct VehicleIntro {
    int32_t uid = 0;
    glm::vec3 pos{0};
    float yaw = 0;
};

// Bike tuning. [V-data] motorcycle.drm vehicle data (ObjectBase +0xC8: u16 +4 0xB00B, class 0x40, +8 = 1 Bike, +0x90 wheel
// list) and its default tuning record (+0x10 -> 0x20C bytes, tru.exe Bike +0x4C4); the model's wheel spheres / markers;
// the skeleton's axle bones. What is inferred is marked [I].
struct BikeTuning {
    float maxSpeed = 5008.0f;       // record +0x00 40 mph -> units/s (280 units = 1 m, tru.exe 0x105B30C g_BikeSpeedMphScale)
    float stopSpeed = 250.4f;       // +0x04 2 mph: slower = stopped (brake holds, back = reverse; 0x790E40 Vehicle_UpdateDriveState)
    float steerFraction = 0.3f;     // +0x1C: the steering limits blend over [steerFraction, 1] * maxSpeed
    float steerLow = 0.5236f, steerHigh = 0.1745f;       // +0x10 / +0x14: front wheel limit, 30 / 10 degrees
    float steerRateLow = 1.658f, steerRateHigh = 1.309f; // +0x18 / +0x1B4: 95 / 75 degrees/s
    float brakeRamp = 1.25f;        // +0x30: seconds for the brakes to bite fully (0x792900 Vehicle_UpdateWheels states 3 / 5)
    float maxTilt = 0.7418f;        // +0x40 42.5 degrees: the body's tilt limit (0x795080 Vehicle::Vehicle constraint)
    // Engine (0x791D10 Vehicle_ComputeEngineTorque): torque (N m) quadratic through (rpm, torque) at +0x78 / +0x90 wheels, +0x7C / +0x94, +0x80 / +0x98,
    // none above the top rpm; one gear (+0x70 gearCount count 1, ratio +0x54); rpm = top rpm at top speed (0x78F860 Vehicle_ComputeGearRatio).
    float rpm[3] = {1000, 10000, 18000}, torque[3] = {30, 20, 20};
    float reverseSpeed = 1877.6f;   // +0x74 reverseTorque 15 mph, reverse ratio +0x6C 4 against gear +0x54 6: rpm top at 10 mph
    float gearRatio = 6, reverseRatio = 4, reverseTorque = 20; // +0x54, +0x6C; +0xBC reverseParam N m in reverse (0x791D10 Vehicle_ComputeEngineTorque)
    // Reverse (0x790E40 Vehicle_UpdateDriveState state 3 -> 2): standing with only the brake held, the reverse gear engages once a frame counter
    // passes +0x1F8 reverseDelay (6 frames at 30 Hz): 7 frames.
    float reverseDelay = 7 / 30.f;
    // Launch / speed burst (0x793680 Bike::Update flag bits 23 / 22, 0x791D10 Vehicle_ComputeEngineTorque): throttle with the brake or hand brake held revs the
    // engine from +0x88 launchRpmLow to +0x8C launchRpmHigh rpm over +0x1C4 launchCharge s (the charge); letting the brake go with the throttle still held
    // drives for +0x1C0 launchTime s with the torque read at the revved rpm, times +0x0C launchTorque x (charge / +0x1C4).
    float launchRpm[2] = {3000, 18000}, launchCharge = 0.3f, launchTime = 0.1f, launchTorque = 10;
    float springHz = 1.8f, springDamping = 0.35f; // +0xA4 / +0xA8, times each wheel's +0x18 (0x792900 Vehicle_UpdateWheels)
    float forceRaise = 0.7f;        // +0x28: wheel forces act 0.7 x (attach -> contact) above the contact (0x792900 Vehicle_UpdateWheels)
    struct Wheel {                  // vehicle data +0x90 wheels list (0x28 bytes) + the model's HInfo
        float rest = 0;             // +0x00 suspension ray beyond the radius (spring rest), units
        float friction = 0;         // +0x08 frictionScale [I: the tyres' friction peak]
        float brake = 0;            // +0x0C brake friction [I: units/frame^2 per mass share]
        float slide = 0;            // +0x10 hand brake friction (record +0x52 bit 2), the same units
        float drive = 0;            // +0x14 share of the engine torque
        float springScale = 1;      // +0x18 suspensionTravel spring frequency factor
        uint32_t flags = 0;         // +0x1C bit 0 steered
        uint8_t sphere = 0;         // +0x22
        glm::vec3 attach{0};        // sphere (+0x22 = its head[3]) x, y at marker (+0x23) z, model space
        float radius = 0, mass = 0; // the sphere's
    };
    std::vector<Wheel> wheels;
    std::shared_ptr<const physics::ObjectPhysics> body; // motorcycle.drm model 0: chassis primitives and mass
    physics::VehicleSpec vehicle;   // the above for physics::Scene (wheels, engine; vehicle.physics = body)
    // Fall damage (tru.exe 0x793680 Bike::Update): drop below the take-off height (units) and health damage (kDamageAbsolute).
    float fallMin = 3792.67f, fallMid = 4819.85f, fallMax = 4977.88f; // +0x190 / +0x194 / +0x198
    float damageA = 5, damageB = 100, damageLethal = 1650;           // +0x184 fallDamage / +0x188 / +0x18C
    glm::vec3 frontAxle{0, -206.6f, 104.1f}, rearAxle{0, 256.8f, 98.8f}; // model space, bones 5 / 8 of the skeleton
    float wheelRadius = 104.0f;     // axle height in the bind pose
    // Lean (0x793680 Bike::Update): the body's roll servo targets (steer / limit) x min(1, |v| / (leanSpeed x maxSpeed)) x leanMax into
    // the turn with a wheel on the ground, 0 in the air; it corrects 0.1 of the error per 30 Hz frame [I units: 3/s].
    float leanMax = 0.5236f, leanSpeed = 0.675f; // +0xB0 30 degrees, +0xB8
    // Air control (0x793680 Bike::Update, no wheel on the ground): f = (steer / limit) x v / maxSpeed; a torque +0x44 airTorque x f N m about the
    // body's up and a force +0x48 airForce x f N along its side (record N m / N: x 280^2/30^2 and 280/30^2 into game units).
    float airYaw = 300, airSide = 2600;
    // Stunts (0x790E40 Vehicle_UpdateDriveState states, 0x792900 Vehicle_UpdateWheels, 0x7918B0 Vehicle_UpdatePowerSlide, 0x790920 Vehicle_UpdateDonut); times in seconds (the record's frames / 30).
    uint8_t stuntFlags = 5;         // +0x52 flags: bit 0 burnout state 7, bit 2 hand brake slide friction, bit 3 launch wheelie
    float handBrakeRamp = 0.5f;     // +0x38 handBrakeBiteTime: the hand brake bites over it
    float burnoutCharge = 0.2f, burnoutSpin = 52.36f; // +0x34 burnoutSpinUpTime s; +0x144 burnoutWheelSpin 500 / 286.48 rad per frame -> rad/s, rear wheel
    float slideSpeed = 2087;        // +0xE0 powerSlideMinSpeed 15 mph: power slide above it, donut below (units/s)
    float slideLean = 0.2618f, slideBrakeRamp = 4.25f; // +0xE4 powerSlideExitSpeed 15 degrees, +0x1B8
    glm::vec3 slidePush{1523.8f, 1015.9f, -160.7f};     // rear wheel, N: +0x1D4 powerSlidePushOut outward, -+0x1D8 powerSlidePushBack back, +0xC4 powerSlideLean down
    float slideIn = 5 / 30.f, slideHold = 10 / 30.f, slideOut = 5 / 30.f; // +0x1E4 powerSlideFramesIn, +0x1EC powerSlideFramesHold, +0x1F4
    float donutPush = 6750, donutIn = 10 / 30.f, donutLean = 0.1745f;   // +0xEC donutForce N rear outward, +0xF4 donutRampFrames, +0x114 10 degrees
    // [I] Jolt's tyres let the data's stunt pushes spin the bike round several times a second (the exe's wheel
    // constraints and donut anchor body hold it): the spin is capped in a power slide / donut.
    float stuntYawRate = 2.5f;      // rad/s
    // [I]:
    float mountReach = 250, dismountSpeed = 200;     // units, units/s
    float ramSpeed = 800, ramDamage = 0.5f;          // units/s; health per unit/s of speed
    float wheelbase() const { return frontAxle.y < rearAxle.y ? rearAxle.y - frontAxle.y : frontAxle.y - rearAxle.y; }
};
// Reads the default tuning record and the axles of pc-w\motorcycle.drm. Throws cdc::FormatError.
BikeTuning loadBikeTuning(const cdc::Drm& motorcycle);
// Lara's riding clips (motorcycle.drm animation list); AnimLibrary keeps them as "motorcycle:<name>".
extern const std::vector<std::string_view> kBikeClipNames;

enum class BikePhase : uint8_t { Parked, Mount, Ride, Dismount };
std::string_view bikePhaseName(BikePhase p);

// Stunts (0x790E40 Vehicle_UpdateDriveState states 7 / 11 / 10); the launch wheelie of the record's flags is off in the data (+0x52 bit 3 clear).
enum class BikeStunt : uint8_t { None, Burnout, PowerSlide, Donut };

struct Bike {
    int32_t uid = 0;
    std::string unit;     // unit whose frame `pos` is in (the intro's, then wherever it was last ridden)
    glm::vec3 pos{0};     // ground point under the model origin, `unit` frame
    float yaw = 0, pitch = 0, roll = 0; // heading (model -Y forward), nose-up pitch, roll (+ = left side down)
    float speed = 0;      // along the heading, units/s; < 0 reversing
    float steer = 0;      // front wheel angle, rad (+ = left)
    float wheel = 0, rearWheel = 0; // wheel spin, rad (the rear spins on in a burnout)
    glm::vec3 vel{0};     // body velocity, units/s
    bool air = false;     // no wheel on the ground
    float airStartZ = 0;  // world z at take-off (fall damage)
    float airT = -1, landT = -1; // seconds since the take-off / the landing, -1 = none
    float brakeT = 0;     // seconds the brakes have been on (BikeTuning::brakeRamp)
    float rpm = 0, throttle = 0; // engine, as of the last step
    float launchCharge = 0, launchT = -1, launchRpm = 0; // s revved (+0x43C); s since the launch (+0x778), -1 none; its rpm (+0x770 launchRpm_770)
    float reverseT = 0;   // seconds the brake has been held at a standstill (BikeTuning::reverseDelay)
    BikeStunt stunt = BikeStunt::None;
    float stuntT = 0;     // seconds in the stunt (burnout: the charge)
    int8_t stuntDir = 0;  // power slide / donut: +1 left, -1 right
    physics::VehicleDrive drive; // input for the next physics step
    glm::vec3 kick{0};    // velocity added in the next physics step (ram)
    std::optional<glm::vec3> simWorld; // world origin after the last physics step; nullopt: no Jolt body (parked, new)
    BikePhase phase = BikePhase::Parked;
    double t = 0;         // seconds into the mount / dismount clip
    // previous tick (world frame) for interpolation
    glm::vec3 prevPos{0};
    float prevYaw = 0, prevPitch = 0, prevRoll = 0, prevSteer = 0, prevWheel = 0, prevRearWheel = 0;
};

// The bike skeleton's local pose: wheels (bones 5, 8) spun, handlebars (bone 3) turned by the interpolated steer.
std::vector<anim::LocalTransform> bikePose(const scene::Skeleton& skeleton, const Bike& b, double alpha);

// ---- The yacht she can drive (Boat.cpp; docs/GAMEPLAY.md "Driving the yacht"). Ours: tru.exe's yachts stay at anchor,
// so every number here is [I] unless marked. The yacht is the loose Jolt body it already is (physics::Scene::setLoose,
// afloat by Scene::Impl::buoyancy); driving adds an acceleration and a spin to that body each tick (Scene::setLooseDrives).

// A steering wheel of a drivable yacht, in the yacht's model space (-X = bow, +Y = starboard), so it follows the hull.
struct BoatHelm {
    glm::vec3 mount{0}; // where she stands to take the wheel, and where leaving it puts her: on the deck her feet reach
    glm::vec3 seat{0};  // her root at the wheel, facing the bow
    glm::vec3 wheel{0}; // the wheel's centre [V-data: the mesh's ring] (the interaction icon's place)
    // Where the camera on foot sits and looks once she stands on the mount spot facing the bow, the yacht's space
    // [V-test: BoatReal.HelmCameraOrbitsTheYachtFromOutside, which bounds the step at the hand-over]. Leaving the wheel
    // the helm camera flies there, so that the camera on foot takes over without a jump.
    glm::vec3 footEye{0}, footLook{0};
};
struct BoatSpec {
    std::string_view unit;       // the yacht's unit: its sea, its floor and the things below are this unit's
    int32_t uid = 0;             // the yacht's intro
    std::vector<BoatHelm> helms; // the first in reach takes
    // Level objects placed about the anchored hull without being tied to it by their scripts (its cabin's sound
    // volume, its water-line foam): once the yacht has been driven they are where the hull is. The deck's checkpoint
    // likewise (its touch test and its respawn place).
    std::vector<int32_t> riders;
    int32_t deckCheckpoint = 0;
    // Water the collision leaves open where the level shows rock: circles (x, y, radius) in the unit's frame the hull
    // does not enter, beside the depth rule.
    std::vector<glm::vec3> noGo;
};
// The drivable yacht of `unit`, by its intro `uid` when given; null when there is none.
const BoatSpec* boatSpec(std::string_view unit, int32_t uid = 0);

struct BoatTuning {
    float mountReach = 250;       // units from the mount spot (as BikeTuning::mountReach), feet within mountHeight of it
    float mountHeight = 150;
    float mountTime = 0.5f;       // seconds from her standing spot onto the seat, and back
    float accel = 1750;           // units/s^2 at full ahead; the water's drag (about 0.87 /s) sets the top speed, 2000 units/s
    float reverse = 0.4f;         // share of it astern
    float spoolUp = 0.7f, spoolDown = 1.5f; // throttle change per second towards / away from the stick
    float rudderRate = 2.0f;      // rudder change per second
    float keel = 2.5f;            // 1/s: sideways speed lost
    float turn = 0.75f;           // rad/s^2 at full rudder with way on
    float steerSpeed = 900;       // units/s of way for the full turn (none standing still with the engine idle)
    float propWash = 0.35f;       // share of the full turn the engine alone gives the rudder (turning away from an edge)
    float yawDamp = 1.2f;         // 1/s
    float bank = 2.2f;            // rad/s^2 about the bow at full rudder with way on: she leans into the turn
    float brake = 1.5f;           // 1/s: the wheel let go, the hull is braked until slower than restSpeed
    float restSpeed = 30, restSpin = 0.02f; // units/s, rad/s
    // The playable sea: water of the yacht's unit with its floor at least minDepth under the volume's top (the hull's
    // lowest point reaches 890 under it in a swell trough [V-data: collider box, recorded heave]).
    float minDepth = 1000, floorReach = 9000;
    // ... and nothing of the level over it up to this height above the water: a rock stack, a cliff, the brow of one
    // (the bay's stacks overhang their feet; the yacht is 2700 tall).
    float overhead = 20000;
    float lookAhead = 1.2f;       // seconds of travel tested ahead of each hull point
    float edgeBrake = 3.0f;       // 1/s: speed towards a point that is not navigable
    float edgePush = 300;         // units/s^2 back from one the hull is already over
    // The tested points: 7 along by 3 across a box about the hull (half length, half beam; the hull itself is 3500 by
    // 1030). The margin keeps her out of clefts as wide as herself and off rock that slopes under the water, where the
    // hull's Jolt contacts alone wedged her at a tilt (seen at the north shore's stacks); the spacing (1200 by 1700)
    // lets nothing wider than 2100 between the points (a BoatSpec::noGo circle is at least 1100 in radius).
    glm::vec2 hull{3600, 1700};
    // The helm camera (World::updateBoatCamera) [I]: it orbits a point of the hull over the cabin roof, from outside.
    glm::vec3 camPivot{300, 0, 1950};           // the yacht's model space (the hardtop arch ends at z 1864)
    float camDistance = 6800;                   // units from the pivot: the whole hull in view from astern
    float camPitchLo = -1.1f, camPitchHi = 0.0f; // rad; she looks along the pitch, so below 0 the camera is above
    float camPitch = -0.34f;                    // where the pitch goes taking the wheel and sailing without looking
    float camSwing = 1.5f, camSwingSpeed = 1000; // 1/s behind the stern at camSwingSpeed and faster, with no look input
    float camEase = 5000;                       // units/s the boom lengthens again after level rock shortened it
    float camClear = 60;                        // units kept off what shortened it
};

struct Boat {
    int32_t uid = 0;
    BikePhase phase = BikePhase::Parked; // Mount / Dismount: her way onto and off the seat
    uint8_t helm = 0;      // BoatSpec::helms index
    double t = 0;          // seconds into Mount / Dismount
    float throttle = 0;    // engine, -1 .. 1 (follows the stick)
    float rudder = 0;      // -1 (port) .. 1 (starboard)
    bool coast = false;    // the wheel was let go under way: braked to a stop
    glm::vec3 from{0};     // Mount: where she stood, the yacht's model space
    float fromYaw = 0;     // ... and her heading against the bow's
    // The hull's velocity and turn rate after the last physics step. The push is worked out from these and the scripted
    // object's pose, not from the physics scene: a loaded game's bodies take their saved motion only in its first step.
    glm::vec3 vel{0};
    float spin = 0;
};

} // namespace ou::game
