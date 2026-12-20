#include "Survival.h"
#include "Player.h"
#include "Sound.h"
#include "World.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr float PillagerDetection = 14.0f;
constexpr float PillagerLeash = 20.0f;
constexpr float PillagerReach = 1.65f;
constexpr float PillagerWindup = .34f;
constexpr float PillagerRecovery = 1.10f;

glm::vec2 horizontal(const glm::vec3& position) { return {position.x, position.z}; }

bool pillagerLineClear(const World& world, glm::vec3 from, glm::vec3 to) {
    const glm::vec3 delta = to - from;
    const float distance = glm::length(delta);
    if (!world.collisionReady(glm::min(from, to), glm::max(from, to))) return false;
    RayHit hit;
    return distance <= .001f || !world.raycast(from, delta, distance, hit);
}
}

bool SurvivalWorld::pillagerFooting(const World& world, glm::vec2 center, float height,
                                   float low, float high, float& surface) const {
    if (!villageFooting(world, center, height, low, high, surface)) return false;
    const glm::vec3 feet(center.x, surface + .01f, center.y);
    const glm::vec3 minimum = feet - glm::vec3(HumanoidMobHalfWidth, 0, HumanoidMobHalfWidth);
    const glm::vec3 maximum = feet + glm::vec3(HumanoidMobHalfWidth, HumanoidMobHeight, HumanoidMobHalfWidth);
    return !world.aabbTouchesBlock(minimum, maximum, Block::Lava) &&
           !world.aabbTouchesBlock(minimum, maximum, Block::Water) &&
           !world.aabbTouchesBlock(minimum, maximum, Block::Cactus);
}

glm::vec2 SurvivalWorld::pillagerHeading(Animal& raider, const World& world, const glm::vec3& goal) {
    const glm::vec2 toGoal = horizontal(goal - raider.position);
    const float remaining = glm::length(toGoal);
    if (remaining < .18f && std::abs(raider.position.y - goal.y) < .8f) return {};

    const glm::vec2 offset = raider.detourWaypoint - horizontal(raider.position);
    if (raider.detourTimer > 0 && glm::dot(offset, offset) > .04f) return glm::normalize(offset);
    raider.detourTimer = 0;

    if (remaining >= .18f) {
        const glm::vec2 direction = toGoal / remaining;
        const float probeDistance = std::min(.85f, remaining);
        float surface;
        if (pillagerLineClear(world, raider.position + glm::vec3(0, .9f, 0), goal + glm::vec3(0, .9f, 0)) &&
            pillagerFooting(world, horizontal(raider.position) + direction * probeDistance,
                            raider.position.y, -1.02f, 1.03f, surface))
            return direction;
    }
    if (!pillagerNavigationBudget_ || !raider.grounded) return {};
    --pillagerNavigationBudget_;
    ++navigationQueriesLastTick_;

    // Short loaded-terrain detours only. The heap and visited cells have fixed
    // storage even when dozens of raiders are blocked in the same frame.
    constexpr int Radius = 7, Side = Radius * 2 + 1, VerticalRadius = 3, Levels = VerticalRadius * 2 + 1;
    constexpr int MaxNodes = 224, MaxExpanded = 88;
    const glm::ivec3 start(glm::floor(raider.position + glm::vec3(0, .49f, 0)));
    const glm::ivec3 destination(glm::floor(goal + glm::vec3(0, .49f, 0)));
    struct Node {
        glm::ivec3 cell;
        glm::vec2 first;
        float height;
        int cost, priority, order;
    };
    const auto heuristic = [&](glm::ivec3 cell) {
        const glm::ivec3 difference = glm::abs(destination - cell);
        return difference.x + difference.y + difference.z;
    };
    const auto lessUrgent = [](const Node& a, const Node& b) {
        return a.priority != b.priority ? a.priority > b.priority : a.order > b.order;
    };
    const auto cellIndex = [&](glm::ivec3 cell) {
        const glm::ivec3 local = cell - start + glm::ivec3(Radius, VerticalRadius, Radius);
        return (local.y * Side + local.z) * Side + local.x;
    };
    std::array<int, Side * Side * Levels> visited{};
    std::array<Node, MaxNodes> heap;
    int count = 1, admitted = 1, expanded = 0;
    int bestDistance = heuristic(start);
    glm::vec2 waypoint(0);
    heap[0] = {start, {}, raider.position.y, 0, bestDistance, 0};
    visited[cellIndex(start)] = 1;
    constexpr std::array<glm::ivec3, 4> directions{{{1,0,0}, {0,0,1}, {-1,0,0}, {0,0,-1}}};
    while (count && expanded < MaxExpanded) {
        std::pop_heap(heap.begin(), heap.begin() + count, lessUrgent);
        const Node node = heap[--count];
        if (node.cost + 1 != visited[cellIndex(node.cell)]) continue;
        ++expanded;
        const int distance = heuristic(node.cell);
        if (distance < bestDistance) {
            waypoint = node.first;
            bestDistance = distance;
            if (!distance) break;
        }
        for (const glm::ivec3& step : directions) {
            const glm::ivec3 neighbor = node.cell + step;
            if (std::abs(neighbor.x - start.x) > Radius || std::abs(neighbor.z - start.z) > Radius) continue;
            const glm::vec2 center(neighbor.x + .5f, neighbor.z + .5f);
            for (int change : {0, 1, -1}) {
                const glm::ivec3 cell = neighbor + glm::ivec3(0, change, 0);
                if (std::abs(cell.y - start.y) > VerticalRadius || admitted == MaxNodes) continue;
                const int index = cellIndex(cell);
                const int cost = node.cost + (change == 0 ? 1 : 2);
                if (visited[index] && visited[index] <= cost + 1) continue;
                float surface;
                if (!pillagerFooting(world, center, float(cell.y), -.49f, .48f, surface) ||
                    std::abs(surface - node.height) > 1.03f)
                    continue;
                visited[index] = cost + 1;
                heap[count++] = {cell, node.cost ? node.first : center, surface + .01f,
                                 cost, cost + heuristic(cell), admitted++};
                std::push_heap(heap.begin(), heap.begin() + count, lessUrgent);
            }
        }
    }
    if (bestDistance == heuristic(start)) {
        raider.thinkTimer = .65f;
        return {};
    }
    raider.detourWaypoint = waypoint;
    raider.detourTimer = .85f;
    return glm::normalize(waypoint - horizontal(raider.position));
}

void SurvivalWorld::updatePillagerTactics(Animal& raider, float dt, const World& world, Player& player) {
    const glm::vec3 delta = player.position() - raider.position;
    const float distanceSquared = glm::dot(delta, delta);
    const glm::vec2 toward = horizontal(delta);
    const float horizontalDistance = glm::length(toward);
    const glm::vec2 facing = horizontalDistance > .001f ? toward / horizontalDistance : raider.attackFacing;
    const glm::vec3 mouth = raider.position + glm::vec3(0, 1.1f, 0);
    const glm::vec3 target = player.position() + glm::vec3(0, 1.1f, 0);
    const bool canEngage = !player.isCreative() && !player.isSpectator() && !player.isDead() &&
                           glm::distance(horizontal(player.position()), horizontal(raider.home)) < PillagerLeash;
    raider.detourTimer = std::max(0.0f, raider.detourTimer - dt);
    if (!canEngage) raider.memoryTimer = 0;

    if (raider.attackWindup > 0) {
        raider.heading = {};
        const bool sameTarget = canEngage && raider.attackTargetRevision == player.positionRevision();
        raider.attackWindup = sameTarget ? std::max(0.0f, raider.attackWindup - dt) : 0.f;
        if (raider.attackWindup > 0) return;
        raider.attackCooldown = PillagerRecovery;
        raider.thinkTimer = 0;
        if (sameTarget && distanceSquared <= PillagerReach * PillagerReach &&
            glm::dot(raider.attackFacing, facing) >= .50f && pillagerLineClear(world, mouth, target)) {
            const float previousHealth = player.health();
            player.damagePhysical(2.0f, PlayerDamageSource::Melee, mouth);
            if (player.health() < previousHealth)
                player.applyImpulse({raider.attackFacing.x * 1.65f, .32f, raider.attackFacing.y * 1.65f});
        }
        return;
    }

    if (canEngage && raider.grounded && raider.attackCooldown <= 0 &&
        distanceSquared <= PillagerReach * PillagerReach && pillagerLineClear(world, mouth, target)) {
        raider.attackFacing = facing;
        raider.attackTargetRevision = player.positionRevision();
        raider.attackWindup = PillagerWindup;
        raider.heading = {};
        raider.detourTimer = 0;
        if (sounds_) sounds_->playMobAmbient(MobSoundType::Pillager, raider.position);
        return;
    }
    if (raider.thinkTimer > 0) return;

    if (canEngage && distanceSquared < PillagerDetection * PillagerDetection &&
        pillagerLineClear(world, mouth, target)) {
        raider.rememberedTarget = player.position();
        raider.memoryTimer = 4.5f;
    }
    const bool pursuing = raider.memoryTimer > 0;
    const glm::vec3 goal = pursuing ? raider.rememberedTarget : raider.home;
    raider.thinkTimer = pursuing ? .24f : .60f;
    const glm::vec2 offset = horizontal(goal - raider.position);
    if (!pursuing && glm::dot(offset, offset) < 1.0f) {
        raider.heading = {};
        raider.detourTimer = 0;
        return;
    }
    if (pursuing && distanceSquared <= PillagerReach * PillagerReach && raider.attackCooldown > 0) {
        raider.heading = {};
        return;
    }
    raider.heading = pillagerHeading(raider, world, goal);
    if (glm::dot(raider.heading, raider.heading) > .01f) raider.attackFacing = raider.heading;
}

void SurvivalWorld::movePillager(Animal& raider, World& world, glm::vec3 move, float dt, glm::vec3& next) {
    if (raider.grounded && glm::dot(raider.heading, raider.heading) > .01f) {
        float surface;
        if (!pillagerFooting(world, horizontal(raider.position) + raider.heading * .55f,
                            raider.position.y, -1.02f, 1.03f, surface)) {
            move.x = raider.velocity.x;
            move.z = raider.velocity.z;
            raider.detourTimer = 0;
            raider.thinkTimer = std::min(raider.thinkTimer, .12f);
        }
    }
    moveVillager(raider, world, move, dt, next);
    const glm::vec2 traveled = horizontal(next - raider.position);
    raider.gait = std::fmod(raider.gait + glm::length(traveled) * 8.f, 6.2831853f);
    const float motion = std::min(1.f, glm::length(traveled) / std::max(.001f, dt));
    raider.modelMotion += (motion - raider.modelMotion) * (1 - std::exp(-dt * 12));
    if (raider.detourTimer > 0 && glm::length(raider.detourWaypoint - horizontal(next)) < .20f) {
        raider.detourTimer = 0;
        raider.thinkTimer = 0;
    }
}

void SurvivalWorld::appendPillagerModel(std::vector<RenderCuboid>& out, const Animal& raider, float scale) {
    const glm::vec3 forward(raider.attackFacing.x, 0, raider.attackFacing.y);
    const glm::vec3 side(forward.z, 0, -forward.x);
    const float yaw = std::atan2(-forward.x, forward.z);
    const float walk = std::sin(raider.gait) * raider.modelMotion;
    const float raised = raider.attackWindup > 0 ? 1.0f - raider.attackWindup / PillagerWindup : 0.0f;
    const float followThrough = std::clamp((raider.attackCooldown - (PillagerRecovery - .22f)) / .22f, 0.f, 1.f);
    const auto part = [&](glm::vec3 offset, glm::vec3 size, glm::vec3 color, glm::vec3 direction = {}) {
        if (raider.hurtFlash > 0) color = glm::mix(color, glm::vec3(1, .08f, .06f), .68f);
        const glm::vec3 center = raider.position + (side * offset.x + glm::vec3(0, offset.y, 0) +
                                                   forward * offset.z) * scale;
        out.push_back({center, size * scale, color, direction, yaw, -1, true});
    };
    part({0, 1.33f, 0}, {.45f, .46f, .40f}, {.63f, .57f, .50f});
    part({0, 1.38f, .206f}, {.29f, .08f, .025f}, {.18f, .21f, .23f});
    part({0, .82f, 0}, {.48f, .60f, .35f}, {.35f, .41f, .48f});
    part({0, .63f, .179f}, {.46f, .10f, .022f}, {.33f, .22f, .15f});
    part({-.13f, .29f, walk * .085f}, {.20f, .57f, .25f}, {.20f, .22f, .25f});
    part({.13f, .29f, -walk * .085f}, {.20f, .57f, .25f}, {.20f, .22f, .25f});
    part({-.30f, .86f, -walk * .11f}, {.13f, .42f, .17f}, {.39f, .45f, .50f});
    part({.30f, .86f + raised * .28f, .05f + raised * .14f + followThrough * .18f},
         {.13f, .39f, .17f}, {.39f, .45f, .50f});
    part({.33f, .72f + raised * .70f + followThrough * .14f, .18f + raised * .19f + followThrough * .28f},
         {.08f, .55f, .09f},
         raider.attackWindup > 0 ? glm::vec3(.91f, .63f, .28f) : glm::vec3(.57f, .62f, .66f),
         {0, 1, .35f - raised * .65f + followThrough * 1.7f});
}
