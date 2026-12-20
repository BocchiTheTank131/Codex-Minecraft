#include "Survival.h"
#include "Building.h"
#include "Weather.h"
#include "SaveFile.h"
#include "SaveValidation.h"
#include "Persistence.h"
#include "Sound.h"
#include "UiLayout.h"
#include "Definitions.h"
#include "Player.h"
#include "World.h"
#include "SpriteManifest.h"
#include "Explosion.h"
#include "VillagerModel.h"
#include "LivestockModel.h"
#include "LivestockMovement.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <functional>
#include <limits>
#include <random>
#include <sstream>
#include <set>
#include <thread>

namespace {
constexpr char InventoryMagic[8] = {'V', 'X', 'I', 'N', 'V', '8', '\0', '\0'};
constexpr char MobMagic[8] = {'V', 'X', 'M', 'O', 'B', '1', '\0', '\0'};
constexpr int PassiveMobCap = 52;
constexpr float PassiveSpawnCooldown = 10.0f; // v2.20.1: twice the former 20-second rate.
constexpr int HostileMobCap = 18;
constexpr int NaturalSpawnCandidates = 16;
constexpr int NightHostileBonusCandidates = 8;
constexpr float HostileCandidateChance = .52f;
constexpr std::size_t BillboardMobCount = sizeof(SpriteAssets) / sizeof(SpriteAssets[0]);
enum class BillboardBehavior { ExplosiveChase, MeleeChase, RangedAttack, WallClimbLunge };
struct BillboardMobDefinition {
    std::string name;
    BillboardBehavior behavior = BillboardBehavior::MeleeChase;
    float health = 20.0f;
    float wanderSpeed = 1.5f;
    float chaseSpeed = 4.5f;
    float damage = 2.0f;
    float attackCooldown = 1.0f;
    float detectionRange = 16.0f;
    float spawnWeight = 1.0f;
    MobSoundType sound = MobSoundType::BillboardHostile;
};
const std::array<BillboardMobDefinition, BillboardMobCount>& billboardMobDefinitions() {
    static const auto definitions = [] {
        std::array<BillboardMobDefinition, BillboardMobCount> result{};
        for (std::size_t index = 0; index < BillboardMobCount; ++index) {
            const std::string filename = SpriteAssets[index].name;
            result[index].name = filename.substr(0, filename.find_last_of('.'));
            if (result[index].name == "HitoriGotoh") {
                result[index].behavior = BillboardBehavior::ExplosiveChase;
            } else if (result[index].name == "KitaIkuyo") {
                result[index].behavior = BillboardBehavior::MeleeChase;
                result[index].detectionRange = 35.0f;
            } else if (result[index].name == "NijikaIjichi") {
                result[index].behavior = BillboardBehavior::RangedAttack;
            } else if (result[index].name == "RyoYamada") {
                result[index].behavior = BillboardBehavior::WallClimbLunge;
            }
        }
        return result;
    }();
    return definitions;
}
MobSoundType mobSoundType(std::uint8_t id) {
    return id >= 6 && id < 6 + BillboardMobCount
        ? billboardMobDefinitions()[id - 6].sound : static_cast<MobSoundType>(id);
}
std::string billboardMobName(std::size_t index) {
    return billboardMobDefinitions()[index].name;
}
bool pick(Item i) {
    return itemDefinition(i).tool == ToolKind::Pickaxe;
}
bool axe(Item i) {
    return itemDefinition(i).tool == ToolKind::Axe;
}
bool shovel(Item i) {
    return itemDefinition(i).tool == ToolKind::Shovel;
}
int tier(Item i) {
    return itemDefinition(i).tier;
}
template <class T> bool wr(std::ofstream& f, const T& v) {
    f.write(reinterpret_cast<const char*>(&v), sizeof(v));
    return !!f;
}
template <class T> bool rd(std::ifstream& f, T& v) {
    f.read(reinterpret_cast<char*>(&v), sizeof(v));
    return !!f;
}
bool same(Item item, const ItemStack& s) {
    return !s.empty() && s.item == item;
}
bool raySphere(const glm::vec3& o,
               const glm::vec3& ray,
               const glm::vec3& center,
               float reach,
               float radius,
               float& along) {
    const glm::vec3 delta = center - o;
    const float projection = glm::dot(delta, ray);
    const glm::vec3 perpendicular = delta - ray * projection;
    const float discriminant = radius * radius - glm::dot(perpendicular, perpendicular);
    if (discriminant < 0) return false;
    const float halfChord = std::sqrt(discriminant);
    if (projection + halfChord < 0) return false;
    along = std::max(0.f, projection - halfChord);
    return along <= reach;
}
bool rayBox(const glm::vec3& origin, const glm::vec3& ray,
            const glm::vec3& minimum, const glm::vec3& maximum,
            float reach, float& along) {
    float nearT = 0.0f, farT = reach;
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(ray[axis]) < 0.00001f) {
            if (origin[axis] < minimum[axis] || origin[axis] > maximum[axis]) return false;
            continue;
        }
        float first = (minimum[axis] - origin[axis]) / ray[axis];
        float second = (maximum[axis] - origin[axis]) / ray[axis];
        if (first > second) std::swap(first, second);
        nearT = std::max(nearT, first);
        farT = std::min(farT, second);
        if (farT < nearT) return false;
    }
    along = nearT;
    return true;
}
// Use the same complete hitbox for clearance, sweeps and support.
bool billboardTerrainLoaded(const World& world, const glm::vec2& center) {
    for (int z = int(std::floor(center.y - BillboardMobHalfWidth));
         z <= int(std::floor(center.y + BillboardMobHalfWidth)); ++z)
        for (int x = int(std::floor(center.x - BillboardMobHalfWidth));
             x <= int(std::floor(center.x + BillboardMobHalfWidth)); ++x)
            if (!world.hasLoadedChunkAt(x, z)) return false;
    return true;
}
bool billboardTouchesSolid(const World& world, const glm::vec3& feet) {
    const glm::vec3 extent(BillboardMobHalfWidth, 0, BillboardMobHalfWidth);
    return !billboardTerrainLoaded(world, {feet.x, feet.z}) ||
        world.aabbIntersectsSolid(feet - extent,
                                  feet + extent + glm::vec3(0, BillboardMobHeight, 0));
}

// Clip an axis displacement against every collision box along its swept AABB.
// No endpoint-only test: even a fast fall must cross the first supporting face.
bool sweepBillboardAxis(const World& world, glm::vec3& feet, int axis, float amount) {
    if (amount == 0.0f) return false;
    constexpr float epsilon = .0001f;
    const glm::vec3 minimum = feet + glm::vec3(-BillboardMobHalfWidth, 0, -BillboardMobHalfWidth);
    const glm::vec3 maximum = feet + glm::vec3(BillboardMobHalfWidth, BillboardMobHeight, BillboardMobHalfWidth);
    glm::vec3 sweptMin = minimum, sweptMax = maximum;
    sweptMin[axis] += std::min(amount, 0.0f);
    sweptMax[axis] += std::max(amount, 0.0f);
    const glm::ivec3 first(glm::floor(sweptMin + glm::vec3(epsilon)));
    const glm::ivec3 last(glm::floor(sweptMax - glm::vec3(epsilon)));
    float allowed = amount;
    for (int z = first.z; z <= last.z; ++z)
        for (int x = first.x; x <= last.x; ++x) {
            const bool loaded = world.hasLoadedChunkAt(x, z);
            for (int y = std::max(world.minimumY(), first.y); y <= std::min(world.maximumY() - 1, last.y); ++y) {
                glm::vec3 low(x, y, z), high = low + glm::vec3(1);
                if (loaded && !world.blockCollisionBounds({x, y, z}, low, high)) continue;
                bool overlap = true;
                for (int other = 0; other < 3; ++other)
                    if (other != axis && (maximum[other] <= low[other] + epsilon ||
                                          minimum[other] >= high[other] - epsilon)) overlap = false;
                if (!overlap) continue;
                if (amount > 0 && maximum[axis] <= low[axis] + epsilon)
                    allowed = std::min(allowed, std::max(0.0f, low[axis] - maximum[axis]));
                else if (amount < 0 && minimum[axis] >= high[axis] - epsilon)
                    allowed = std::max(allowed, std::min(0.0f, high[axis] - minimum[axis]));
            }
        }
    feet[axis] += allowed;
    return allowed != amount;
}

void moveBillboard(const World& world, glm::vec3& feet, glm::vec3& velocity,
                   const glm::vec3& movement, float dt, bool climb, bool& grounded) {
    // Physics only is subdivided; AI, attacks, navigation and LOD retain their cadence.
    const int steps = std::max(1, int(std::ceil(dt / .025f)));
    const float step = dt / steps;
    for (int i = 0; i < steps; ++i) {
        const bool blockedX = sweepBillboardAxis(world, feet, 0, movement.x * step);
        const bool blockedZ = sweepBillboardAxis(world, feet, 2, movement.z * step);
        if (climb && (blockedX || blockedZ) &&
            billboardTerrainLoaded(world, {feet.x + movement.x * step, feet.z + movement.z * step}) &&
            !billboardTouchesSolid(world, feet + glm::vec3(0, .12f, 0)))
            velocity.y = std::max(velocity.y, 3.2f);
        velocity.y -= 18.0f * step;
        const bool landing = velocity.y <= 0.0f;
        const bool blockedY = sweepBillboardAxis(world, feet, 1, velocity.y * step);
        grounded = blockedY && landing;
        if (blockedY) velocity.y = 0.0f;
    }
}

// Find a nearby collision surface that can support the mob's center and has
// clearance for its entire body. This is shared by navigation and step jumps.
bool billboardFooting(const World& world, const glm::vec2& center, float currentFeet,
                      float minimumRise, float maximumRise, float& surface) {
    if (!billboardTerrainLoaded(world, center)) return false;
    const int x = static_cast<int>(std::floor(center.x));
    const int z = static_cast<int>(std::floor(center.y));
    bool found = false;
    float best = -std::numeric_limits<float>::infinity();
    for (int y = static_cast<int>(std::floor(currentFeet + minimumRise)) - 1;
         y <= static_cast<int>(std::floor(currentFeet + maximumRise)); ++y) {
        const Block block = world.getBlock(x, y, z);
        const BlockGeometryProperties shape = blockGeometry(block);
        if (!isSolid(block) || isWater(block) || block == Block::Cactus ||
            (shape.shape != BlockShape::PartialCube &&
             (shape.shape != BlockShape::Cube || blockDefinition(block).transparent))) continue;
        glm::vec3 low, high;
        if (!world.blockCollisionBounds({x, y, z}, low, high) ||
            center.x <= low.x || center.x >= high.x ||
            center.y <= low.z || center.y >= high.z) continue;
        if (high.y < currentFeet + minimumRise - .02f ||
            high.y > currentFeet + maximumRise + .02f || high.y <= best) continue;
        const glm::vec3 candidate(center.x, high.y + .01f, center.y);
        if (billboardTouchesSolid(world, candidate)) continue;
        best = high.y;
        found = true;
    }
    if (found) surface = best;
    return found;
}

using Recipe = RecipeInfo;
Recipe recipe(int w, int h, std::initializer_list<Ingredient> cells, Item output, int count,
              bool table, bool allowMirror = false, bool shapeless = false) {
    Recipe r;
    r.w = w;
    r.h = h;
    r.output = output;
    r.count = count;
    r.table = table;
    r.allowMirror = allowMirror;
    r.shapeless = shapeless;
    r.category = isTool(output) || isSword(output) || isDurable(output) ? RecipeCategory::Tools
                 : isFood(output) ? RecipeCategory::Food
                 : output == Item::Torch ? RecipeCategory::Misc
                 : itemToBlock(output) != Block::Air ? RecipeCategory::Building
                 : RecipeCategory::Misc;
    std::copy(cells.begin(), cells.end(), r.cells.begin());
    return r;
}
const std::vector<Recipe>& recipes() {
    static const std::vector<Recipe> all = []() {
        std::vector<Recipe> r;
        for(int material=0;material<4;++material) {
            const Item ingredient=std::array<Item,4>{Item::Leather,Item::GoldIngot,Item::IronIngot,Item::Diamond}[material];
            const auto item=[&](int part){return static_cast<Item>(static_cast<int>(Item::LeatherHelmet)+material*4+part);};
            r.push_back(recipe(3,2,{ingredient,ingredient,ingredient,ingredient,Item::None,ingredient},item(0),1,true));
            r.push_back(recipe(3,3,{ingredient,Item::None,ingredient,ingredient,ingredient,ingredient,ingredient,ingredient,ingredient},item(1),1,true));
            r.push_back(recipe(3,3,{ingredient,ingredient,ingredient,ingredient,Item::None,ingredient,ingredient,Item::None,ingredient},item(2),1,true));
            r.push_back(recipe(3,2,{ingredient,Item::None,ingredient,ingredient,Item::None,ingredient},item(3),1,true));
        }
        r.push_back(recipe(3,3,{IngredientGroup::Planks,Item::IronIngot,IngredientGroup::Planks,
            IngredientGroup::Planks,IngredientGroup::Planks,IngredientGroup::Planks,
            Item::None,IngredientGroup::Planks,Item::None},Item::Shield,1,true));
        r.push_back(recipe(1, 1, {Item::Log}, Item::Planks, 4, false));
        r.push_back(recipe(1, 2, {IngredientGroup::Planks, IngredientGroup::Planks}, Item::Stick, 4, false));
        r.push_back(recipe(1, 2, {Item::Coal, Item::Stick}, Item::Torch, 4, false));
        r.push_back(recipe(2,
                           2,
                           {IngredientGroup::Planks, IngredientGroup::Planks,
                            IngredientGroup::Planks, IngredientGroup::Planks},
                           Item::CraftingTable,
                           1,
                           false));
        r.push_back(recipe(3, 1, {Item::Wheat, Item::Wheat, Item::Wheat}, Item::Bread, 1, true));
        for (Item m : {Item::Planks, Item::Cobblestone, Item::IronIngot, Item::GoldIngot, Item::Diamond}) {
            const Ingredient material = m == Item::Planks ? IngredientGroup::Planks : Ingredient(m);
            Item p = m == Item::Planks
                         ? Item::WoodPickaxe
                         : (m == Item::Cobblestone
                                ? Item::StonePickaxe
                                : (m == Item::IronIngot
                                       ? Item::IronPickaxe
                                       : (m == Item::GoldIngot ? Item::GoldPickaxe
                                                               : Item::DiamondPickaxe)));
            Item a = m == Item::Planks ? Item::WoodAxe
                                       : (m == Item::Cobblestone
                                              ? Item::StoneAxe
                                              : (m == Item::IronIngot
                                                     ? Item::IronAxe
                                                     : (m == Item::GoldIngot ? Item::GoldAxe
                                                                             : Item::DiamondAxe)));
            Item s = m == Item::Planks ? Item::WoodShovel
                         : (m == Item::Cobblestone
                                              ? Item::StoneShovel
                                              : (m == Item::IronIngot
                                                     ? Item::IronShovel
                                                     : (m == Item::GoldIngot ? Item::GoldShovel
                                                                             : Item::DiamondShovel)));
            r.push_back(recipe(
                3,
                3,
                {material, material, material, Item::None, Item::Stick, Item::None,
                 Item::None, Item::Stick, Item::None},
                p,
                1,
                true));
            r.push_back(recipe(2, 3,
                {material, material, material, Item::Stick, Item::None, Item::Stick},
                a, 1, true, true));
            r.push_back(recipe(1, 3, {material, Item::Stick, Item::Stick}, s, 1, true));
            Item sword = m == Item::Planks
                             ? Item::WoodSword
                             : (m == Item::Cobblestone
                                    ? Item::StoneSword
                                    : (m == Item::IronIngot
                                           ? Item::IronSword
                                           : (m == Item::GoldIngot ? Item::GoldSword
                                                                   : Item::DiamondSword)));
            r.push_back(recipe(1, 3, {material, material, Item::Stick}, sword, 1, true));
        }
        for(const auto& wood : {std::pair<Item,Item>{Item::SpruceLog,Item::SprucePlanks},
             {Item::JungleLog,Item::JunglePlanks},{Item::AcaciaLog,Item::AcaciaPlanks},{Item::DarkOakLog,Item::DarkOakPlanks}})
            r.push_back(recipe(1,1,{wood.first},wood.second,4,false));
        r.push_back(recipe(2,2,{Item::Dirt,Item::Gravel,Item::Gravel,Item::Dirt},Item::CoarseDirt,4,false));
        for(const auto& ice : {std::pair<Item,Item>{Item::Ice,Item::PackedIce},{Item::PackedIce,Item::BlueIce}})
            r.push_back(recipe(3,3,{ice.first,ice.first,ice.first,ice.first,ice.first,ice.first,ice.first,ice.first,ice.first},ice.second,1,true));
        r.push_back(recipe(1, 1, {Item::BirchLog}, Item::BirchPlanks, 4, false));
        r.push_back(recipe(2,
                           2,
                           {Item::Stone, Item::Stone, Item::Stone, Item::Stone},
                           Item::StoneBricks,
                           4,
                           false));
        r.push_back(recipe(2, 2, {Item::Snowball, Item::Snowball, Item::Snowball, Item::Snowball}, Item::SnowBlock, 1, false));
        r.push_back(recipe(2, 1, {Item::Diorite, Item::Cobblestone},
                           Item::Andesite, 2, false, false, true));
        r.push_back(recipe(3,
                           3,
                           {Item::Cobblestone,
                            Item::Cobblestone,
                            Item::Cobblestone,
                            Item::Cobblestone,
                            Item::None,
                            Item::Cobblestone,
                            Item::Cobblestone,
                            Item::Cobblestone,
                            Item::Cobblestone},
                           Item::Furnace,
                           1,
                           true));
        r.push_back(recipe(3,
                           3,
                           {IngredientGroup::Planks,
                            IngredientGroup::Planks,
                            IngredientGroup::Planks,
                            IngredientGroup::Planks,
                            Item::None,
                            IngredientGroup::Planks,
                            IngredientGroup::Planks,
                            IngredientGroup::Planks,
                            IngredientGroup::Planks},
                           Item::Chest,
                           1,
                           true));
        r.push_back(recipe(3,
                           3,
                           {Item::Stick,
                            Item::None,
                            Item::Stick,
                            Item::Stick,
                            Item::Stick,
                            Item::Stick,
                            Item::Stick,
                            Item::None,
                            Item::Stick},
                           Item::Ladder,
                           3,
                           true));
        r.push_back(recipe(1, 3, {Item::CopperIngot, Item::CopperIngot, Item::CopperIngot}, Item::LightningRod, 1, true));
        r.push_back(recipe(2, 1, {Item::Cobblestone, Item::Vine}, Item::MossyCobblestone, 1, false, false, true));
        r.push_back(recipe(2, 1, {Item::StoneBricks, Item::Vine}, Item::MossyStoneBricks, 1, false, false, true));
        for (Item plank : {Item::Planks, Item::BirchPlanks,Item::SprucePlanks,Item::JunglePlanks,Item::AcaciaPlanks,Item::DarkOakPlanks})
            r.push_back(recipe(2, 3, {plank, plank, plank, plank, plank, plank},
                               Item::WoodenDoor, 3, true));
        r.push_back(recipe(3,
                           1,
                           {IngredientGroup::Planks, IngredientGroup::Planks,
                            IngredientGroup::Planks},
                           Item::WoodenSlab,
                           6,
                           true));
        r.push_back(recipe(3,
                           1,
                           {Item::Stone, Item::Stone, Item::Stone},
                           Item::StoneSlab,
                           6,
                           true));
        r.push_back(recipe(1, 2, {Item::Charcoal, Item::Stick}, Item::Torch, 4, false));
        r.push_back(recipe(3, 1, {Item::SugarCane, Item::SugarCane, Item::SugarCane}, Item::Paper, 3, true));
        r.push_back(recipe(2, 2, {Item::Paper, Item::Paper, Item::Paper, Item::Leather}, Item::Book, 1, false, false, true));
        r.push_back(recipe(3, 3, {IngredientGroup::Planks, IngredientGroup::Planks, IngredientGroup::Planks,
            Item::Book, Item::Book, Item::Book,
            IngredientGroup::Planks, IngredientGroup::Planks, IngredientGroup::Planks}, Item::Bookshelf, 1, true));
        r.push_back(recipe(2, 2, {Item::ClayBall, Item::ClayBall, Item::ClayBall, Item::ClayBall}, Item::Clay, 1, false));
        r.push_back(recipe(2, 2, {Item::Brick, Item::Brick, Item::Brick, Item::Brick}, Item::Bricks, 1, false));
        r.push_back(recipe(3, 1, {Item::SnowBlock, Item::SnowBlock, Item::SnowBlock}, Item::Snow, 6, true));
        const std::pair<Item, Item> compression[] = {
            {Item::Coal, Item::CoalBlock}, {Item::IronIngot, Item::IronBlock},
            {Item::GoldIngot, Item::GoldBlock}, {Item::CopperIngot, Item::CopperBlock},
            {Item::Diamond, Item::DiamondBlock}, {Item::Wheat, Item::HayBale}
        };
        for (const auto& entry : compression) {
            const Item m = entry.first;
            r.push_back(recipe(3, 3, {m,m,m,m,m,m,m,m,m}, entry.second, 1, true));
            r.push_back(recipe(1, 1, {entry.second}, m, 9, false));
        }
        const std::pair<Item, Item> squares[] = {
            {Item::Sand, Item::Sandstone}, {Item::Granite, Item::PolishedGranite},
            {Item::Diorite, Item::PolishedDiorite}, {Item::Andesite, Item::PolishedAndesite}
        };
        for (const auto& entry : squares) {
            const Item m = entry.first;
            r.push_back(recipe(2, 2, {m,m,m,m}, entry.second, m == Item::Sand ? 1 : 4, false));
        }
        const Item woods[]={Item::Planks,Item::BirchPlanks,Item::SprucePlanks,Item::JunglePlanks,Item::AcaciaPlanks,Item::DarkOakPlanks};
        for(int w=0;w<6;++w){const Item p=woods[w];r.push_back(recipe(3,2,{p,Item::None,p,p,p,p},Item(int(Item::OakBoat)+w),1,true));}
        r.push_back(recipe(3,3,{Item::None,Item::IronIngot,Item::None,Item::IronIngot,Item::CopperIngot,Item::IronIngot,Item::None,Item::IronIngot,Item::None},Item::Compass,1,true));
        r.push_back(recipe(3,3,{Item::Paper,Item::Paper,Item::Paper,Item::Paper,Item::Compass,Item::Paper,Item::Paper,Item::Paper,Item::Paper},Item::EmptyMap,1,true));

        // Farming recipes; bowl meals are single stacks so returning the bowl
        // replaces the owned held slot atomically, including a full inventory.
        const Item hoeMaterials[]={Item::Planks,Item::Cobblestone,Item::IronIngot,Item::GoldIngot,Item::Diamond};
        for(int n=0;n<5;++n) {
            const Ingredient m=n==0?Ingredient(IngredientGroup::Planks):Ingredient(hoeMaterials[n]);
            r.push_back(recipe(2,3,{m,m,Item::None,Item::Stick,Item::None,Item::Stick},Item(int(Item::WoodHoe)+n),1,true,true));
        }
        r.push_back(recipe(2,2,{Item::None,Item::IronIngot,Item::IronIngot,Item::None},Item::Shears,1,false,true));
        r.push_back(recipe(3,2,{Item::IronIngot,Item::None,Item::IronIngot,Item::None,Item::IronIngot,Item::None},Item::Bucket,1,true));
        r.push_back(recipe(3,2,{IngredientGroup::Planks,Item::None,IngredientGroup::Planks,Item::None,IngredientGroup::Planks,Item::None},Item::Bowl,4,true));
        r.push_back(recipe(3,3,{IngredientGroup::Planks,Item::None,IngredientGroup::Planks,IngredientGroup::Planks,Item::None,IngredientGroup::Planks,IngredientGroup::Planks,IngredientGroup::Planks,IngredientGroup::Planks},Item::Composter,1,true));
        r.push_back(recipe(1,1,{Item::SugarCane},Item::Sugar,1,false));
        r.push_back(recipe(1,1,{Item::Pumpkin},Item::PumpkinSeeds,4,false));
        r.push_back(recipe(1,1,{Item::MelonSlice},Item::MelonSeeds,1,false));
        r.push_back(recipe(3,3,{Item::MelonSlice,Item::MelonSlice,Item::MelonSlice,Item::MelonSlice,Item::MelonSlice,Item::MelonSlice,Item::MelonSlice,Item::MelonSlice,Item::MelonSlice},Item::Melon,1,true));
        r.push_back(recipe(2,2,{Item::RedMushroom,Item::BrownMushroom,Item::Bowl},Item::MushroomStew,1,false,false,true));
        r.push_back(recipe(3,2,{Item::Beetroot,Item::Beetroot,Item::Beetroot,Item::Beetroot,Item::Beetroot,Item::Bowl},Item::BeetrootSoup,1,true,false,true));
        r.push_back(recipe(2,2,{Item::Carrot,Item::Potato,Item::Beetroot,Item::Bowl},Item::VegetableStew,1,false,false,true));
        r.push_back(recipe(2,2,{Item::Pumpkin,Item::Sugar,Item::Egg},Item::PumpkinPie,1,false,false,true));
        r.push_back(recipe(3,1,{Item::Wheat,Item::SweetBerries,Item::Wheat},Item::Cookie,6,true));
        for(const auto& c:buildingContent()) {
            const Ingredient m(c.ingredient),none(Item::None),stick(Item::Stick);
            switch(c.shape){
            case BuildingShape::Stairs:r.push_back(recipe(3,3,{m,none,none,m,m,none,m,m,m},c.item,4,true,true));break;
            case BuildingShape::Slab:
                if(c.item==Item::OakSlab)r.push_back(recipe(1,1,{Item::WoodenSlab},c.item,1,false));
                else if(c.item==Item::StoneCutSlab)r.push_back(recipe(1,1,{Item::StoneSlab},c.item,1,false));
                else if(c.block>=Block::OakStairs && c.block<=Block::DarkOakShelf)r.push_back(recipe(2,1,{Item::WoodenSlab,m},c.item,3,false));
                else r.push_back(recipe(3,1,{m,m,m},c.item,6,true));break;
            case BuildingShape::Fence:r.push_back(recipe(3,2,{m,stick,m,m,stick,m},c.item,3,true));break;
            case BuildingShape::FenceGate:r.push_back(recipe(3,2,{stick,m,stick,stick,m,stick},c.item,1,true));break;
            case BuildingShape::Trapdoor:r.push_back(recipe(3,2,{m,m,m,m,m,m},c.item,2,true));break;
            case BuildingShape::Door:
                if(c.item==Item::OakDoor)r.push_back(recipe(1,1,{Item::WoodenDoor},c.item,1,false));
                else r.push_back(recipe(2,1,{Item::WoodenDoor,m},c.item,1,false));break;
            case BuildingShape::StrippedLog:r.push_back(recipe(2,1,{blockToItem(c.material),Item::Stick},c.item,1,false));break;
            case BuildingShape::Button:r.push_back(recipe(1,1,{m},c.item,1,false));break;
            case BuildingShape::PressurePlate:r.push_back(recipe(2,1,{m,m},c.item,1,false));break;
            case BuildingShape::Table:r.push_back(recipe(3,2,{m,m,m,stick,none,stick},c.item,1,true));break;
            case BuildingShape::Chair:r.push_back(recipe(2,3,{m,none,m,m,stick,stick},c.item,1,true));break;
            case BuildingShape::Bench:r.push_back(recipe(3,2,{m,m,m,stick,stick,stick},c.item,1,true));break;
            case BuildingShape::Sign:r.push_back(recipe(3,3,{m,m,m,m,m,m,none,stick,none},c.item,3,true));break;
            case BuildingShape::Shelf:r.push_back(recipe(3,2,{stick,none,stick,m,m,m},c.item,2,true));break;
            case BuildingShape::Wall:r.push_back(recipe(3,2,{m,m,m,m,m,m},c.item,6,true));break;
            case BuildingShape::Pane:
                if(c.item==Item::GlassPane)r.push_back(recipe(3,2,{m,m,m,m,m,m},c.item,16,true));
                else r.push_back(recipe(2,1,{Item::GlassPane,c.item==Item::RoseGlassPane?Item::RedFlower:c.item==Item::AmberGlassPane?Item::YellowFlower:Item::Coal},c.item,1,false,false,true));break;
            case BuildingShape::Lantern:r.push_back(recipe(2,2,{Item::IronIngot,Item::Torch,Item::None,Item::IronIngot},c.item,2,false));break;
            case BuildingShape::Chain:r.push_back(recipe(1,2,{Item::IronIngot,Item::IronIngot},c.item,4,false));break;
            case BuildingShape::Candle:r.push_back(recipe(1,2,{Item::Wool,Item::Stick},c.item,4,false));break;
            case BuildingShape::Campfire:r.push_back(recipe(3,3,{none,stick,none,stick,Item::Coal,stick,m,m,m},c.item,1,true));break;
            case BuildingShape::Bed:r.push_back(recipe(3,2,{Item::Wool,Item::Wool,Item::Wool,IngredientGroup::Planks,IngredientGroup::Planks,IngredientGroup::Planks},c.item,1,true));break;
            case BuildingShape::Barrel:r.push_back(recipe(3,3,{m,Item::WoodenSlab,m,m,none,m,m,Item::WoodenSlab,m},c.item,1,true));break;
            case BuildingShape::Painting:r.push_back(recipe(3,3,{stick,stick,stick,stick,m,stick,stick,stick,stick},c.item,1,true));break;
            case BuildingShape::Frame:r.push_back(recipe(3,3,{stick,stick,stick,stick,m,stick,stick,stick,stick},c.item,1,true));break;
            case BuildingShape::Pot:r.push_back(recipe(3,2,{m,none,m,none,m,none},c.item,1,true));break;
            case BuildingShape::Carpet:r.push_back(recipe(2,1,{m,m},c.item,3,false));break;
            case BuildingShape::Path:r.push_back(recipe(2,1,{m,Item::Gravel},c.item,2,false,false,true));break;
            case BuildingShape::Scaffold:r.push_back(recipe(3,2,{m,Item::Vine,m,m,none,m},c.item,6,true));break;
            default:
                if(c.item==Item::ChiseledStoneBricks)r.push_back(recipe(1,2,{Item::StoneBricksSlab,Item::StoneBricksSlab},c.item,1,false));
                else if(c.item==Item::CutSandstone||c.item==Item::PolishedDeepslate)r.push_back(recipe(2,2,{m,m,m,m},c.item,4,false));
                else if(c.item==Item::DeepslateBricks)r.push_back(recipe(2,2,{Item::PolishedDeepslate,Item::PolishedDeepslate,Item::PolishedDeepslate,Item::PolishedDeepslate},c.item,4,false));
                else if(c.item==Item::CrackedDeepslateBricks)r.push_back(recipe(1,2,{Item::DeepslateBricks,Item::DeepslateBricks},c.item,2,false));
                else r.push_back(recipe(1,2,{m,m},c.item,2,false));break;
            }
        }
        r.push_back(recipe(2,1,{Item::CopperIngot,Item::Coal},Item::PowerWire,8,false));
        r.push_back(recipe(1,2,{Item::Stick,Item::Cobblestone},Item::Lever,1,false));
        r.push_back(recipe(3,2,{Item::Torch,Item::PowerWire,Item::Torch,Item::Stone,Item::Stone,Item::Stone},Item::Repeater,1,true));
        r.push_back(recipe(2,2,{Item::Repeater,Item::PowerWire,Item::PowerWire,Item::Stone},Item::AndGate,1,false));
        r.push_back(recipe(2,2,{Item::PowerWire,Item::Repeater,Item::PowerWire,Item::Stone},Item::OrGate,1,false));
        r.push_back(recipe(1,3,{Item::Torch,Item::PowerWire,Item::Stone},Item::NotGate,1,true));
        r.push_back(recipe(3,3,{Item::Glass,Item::Torch,Item::Glass,Item::PowerWire,Item::CopperIngot,Item::PowerWire,Item::Glass,Item::Torch,Item::Glass},Item::PowerLamp,1,true));
        r.push_back(recipe(3,3,{Item::IronIngot,Item::None,Item::IronIngot,Item::IronIngot,Item::Chest,Item::IronIngot,Item::None,Item::IronIngot,Item::None},Item::Hopper,1,true));
        r.push_back(recipe(3,3,{IngredientGroup::Planks,IngredientGroup::Planks,IngredientGroup::Planks,Item::Cobblestone,Item::IronIngot,Item::Cobblestone,Item::Cobblestone,Item::PowerWire,Item::Cobblestone},Item::Piston,1,true));
        r.push_back(recipe(1,2,{Item::SweetBerries,Item::Piston},Item::StickyPiston,1,false));
        r.push_back(recipe(3,2,{Item::Glass,Item::Glass,Item::Glass,Item::PowerWire,Item::CopperIngot,Item::WoodenSlab},Item::DaylightSensor,1,true));
        r.push_back(recipe(3,2,{Item::Cobblestone,Item::Glass,Item::Cobblestone,Item::PowerWire,Item::IronIngot,Item::PowerWire},Item::Observer,1,true));
        r.push_back(recipe(2,2,{Item::Wheat,Item::Carrot,Item::PowerWire,Item::Glass},Item::CropSensor,1,false));
        r.push_back(recipe(3,3,{Item::IronIngot,Item::IronIngot,Item::IronIngot,Item::PowerWire,Item::Hopper,Item::PowerWire,Item::Cobblestone,Item::IronIngot,Item::Cobblestone},Item::AutoHarvester,1,true));
        // Paid acquisition preserves access in pre-V19 worlds without changing
        // a single historical generated chest or requiring a lucky relic roll.
        r.push_back(recipe(3,3,{Item::Paper,Item::GoldIngot,Item::Paper,Item::GoldIngot,Item::Compass,Item::GoldIngot,Item::Paper,Item::GoldIngot,Item::Paper},Item::SurveyorToken,1,true));
        r.push_back(recipe(3,3,{Item::Glass,Item::CopperIngot,Item::Glass,Item::CopperIngot,Item::Diamond,Item::CopperIngot,Item::Glass,Item::CopperIngot,Item::Glass},Item::CavernShard,1,true));
        r.push_back(recipe(3,3,{Item::GoldIngot,Item::Book,Item::GoldIngot,Item::Book,Item::Diamond,Item::Book,Item::GoldIngot,Item::Diamond,Item::GoldIngot},Item::AncientSeal,1,true));
        r.push_back(recipe(3,3,{Item::CopperIngot,Item::SurveyorToken,Item::CopperIngot,Item::IronIngot,Item::Compass,Item::IronIngot,Item::None,Item::GoldIngot,Item::None},Item::SurveyorCompass,1,true));
        r.push_back(recipe(3,3,{Item::IronIngot,Item::CavernShard,Item::IronIngot,Item::Glass,Item::Torch,Item::Glass,Item::None,Item::GoldIngot,Item::None},Item::EchoLantern,1,true));
        r.push_back(recipe(3,3,{Item::CopperIngot,Item::CavernShard,Item::CopperIngot,Item::GoldIngot,Item::IronIngot,Item::GoldIngot,Item::None,Item::CavernShard,Item::None},Item::ResonantCore,1,true));
        r.push_back(recipe(3,3,{Item::Diamond,Item::AncientSeal,Item::Diamond,Item::None,Item::IronPickaxe,Item::None,Item::None,Item::ResonantCore,Item::None},Item::AncientExplorerTool,1,true));
        return r;
    }();
    return all;
}
} // namespace

const std::vector<RecipeInfo>& craftingRecipes() {
    return recipes();
}

Inventory::Inventory() = default;
void Inventory::selectSlot(int s) {
    selectedSlot_ = std::clamp(s, 0, 8);
}
void Inventory::cycleSlot(int d) {
    selectedSlot_ = (selectedSlot_ + d) % 9;
    if (selectedSlot_ < 0)
        selectedSlot_ += 9;
}
bool Inventory::pickBlock(Item item, bool creativeMode) {
    if (item == Item::None)
        return false;
    for (int slot = 0; slot < HotbarSlots; ++slot) {
        if (slots_[static_cast<std::size_t>(slot)].item == item &&
            !slots_[static_cast<std::size_t>(slot)].empty()) {
            selectedSlot_ = slot;
            return true;
        }
    }
    if (!creativeMode)
        return false;
    int destination = selectedSlot_;
    if (!slots_[static_cast<std::size_t>(destination)].empty()) {
        for (int slot = 0; slot < HotbarSlots; ++slot) {
            if (slots_[static_cast<std::size_t>(slot)].empty()) {
                destination = slot;
                break;
            }
        }
    }
    slots_[static_cast<std::size_t>(destination)] =
        {item, isDurable(item) ? 1 : maxStack(item), maxDurability(item)};
    selectedSlot_ = destination;
    return true;
}
Item Inventory::selectedItem() const {
    return selectedStack().empty() ? Item::None : selectedStack().item;
}
const ItemStack& Inventory::selectedStack() const {
    return slots_[selectedSlot_];
}
const ItemStack& Inventory::slot(int i) const {
    static ItemStack none;
    return i >= 0 && i < TotalSlots ? slots_[i] : none;
}
const ItemStack& Inventory::craftSlot(int i) const {
    static ItemStack none;
    return i >= 0 && i < CraftSlots ? crafting_[i] : none;
}
int Inventory::count(Item item) const {
    int n = 0;
    for (const auto& s : slots_)
        if (s.item == item)
            n += s.count;
    return n;
}
int Inventory::maxStack(Item i) {
    return itemDefinition(i).maxStack;
}
int Inventory::maxDurability(Item i) {
    return itemDefinition(i).durability;
}
void Inventory::normalize(ItemStack& s) {
    if (s.item == Item::None || s.count <= 0) {
        s.clear();
        return;
    }
    s.count = std::min(s.count, maxStack(s.item));
    int d = maxDurability(s.item);
    s.durability = d ? std::clamp(s.durability, 1, d) : 0;
}
bool Inventory::canMerge(const ItemStack& a, const ItemStack& b) {
    return !a.empty() && !b.empty() && a.item == b.item && a.identity == b.identity && !isDurable(a.item);
}
int Inventory::add(Item item, int amount, int durability, std::uint32_t identity) {
    if (item == Item::None || amount <= 0)
        return amount;
    int max = maxStack(item);
    if (!isDurable(item))
        for (auto& s : slots_)
            if (s.item == item && s.identity == identity && s.count < max) {
                int n = std::min(amount, max - s.count);
                s.count += n;
                amount -= n;
                if (!amount)
                    return 0;
            }
    for (auto& s : slots_)
        if (s.empty()) {
            int n = std::min(amount, max);
            s = {item, n, isDurable(item) ? (durability < 0 ? maxDurability(item) : durability) : 0, identity};
            normalize(s);
            amount -= n;
            if (!amount)
                return 0;
        }
    return amount;
}
bool Inventory::remove(Item item, int amount) {
    if (count(item) < amount)
        return false;
    for (auto& s : slots_)
        if (s.item == item && amount) {
            int n = std::min(amount, s.count);
            s.count -= n;
            amount -= n;
            normalize(s);
        }
    return true;
}
bool Inventory::consumeSelected(int n) {
    auto& s = slots_[selectedSlot_];
    if (s.count < n)
        return false;
    s.count -= n;
    normalize(s);
    return true;
}
bool Inventory::damageSelectedTool(int n) {
    auto& s = slots_[selectedSlot_];
    if (!isTool(s.item))
        return false;
    s.durability -= n;
    if (s.durability <= 0)
        s.clear();
    return true;
}

void Inventory::clear() {
    hotbarLocks_=0;
    cachedArmorPoints_=-1;equipmentBroke_=false;
    for (auto& stack : equipment_) stack.clear();
    for (ItemStack& stack : slots_)
        stack.clear();
    for (ItemStack& stack : crafting_)
        stack.clear();
    cursor_.clear();
    selectedSlot_ = 0;
}

void Inventory::setCreativeCursor(Item item) {
    if (item == Item::None) {
        cursor_.clear();
        return;
    }
    cursor_ = {item,
               isDurable(item) ? 1 : maxStack(item),
               isDurable(item) ? maxDurability(item) : 0};
}

bool Inventory::handleCreativeClick(
    double mouseX, double mouseY, int width, int height, bool rightClick, bool shiftClick,int page) {
    const UiHit hit = UiLayout::hit(
        UiMode::Creative, mouseX, mouseY, width, height, creativeCatalog().size(),0,0,page);
    return handleCreativeClick(hit,rightClick,shiftClick);
}
bool Inventory::handleCreativeClick(const UiHit& hit,bool rightClick,bool shiftClick) {
    if (hit.kind == UiSlotKind::EquipmentSlot) return clickEquipment(hit.index,rightClick,shiftClick);
    if (hit.kind == UiSlotKind::CreativeItem) {
        if(hit.index<0 || hit.index>=int(creativeCatalog().size()))return false;
        const Item item=creativeCatalog()[static_cast<std::size_t>(hit.index)];
        const int target=item==Item::Shield ? OffhandSlot : armorSlot(item);
        if(shiftClick && target>=0) {
            if(equipment_[target].empty()) {
                equipment_[target]={item,1,maxDurability(item)};cachedArmorPoints_=-1;
            }
            return true;
        }
        setCreativeCursor(creativeCatalog()[static_cast<std::size_t>(hit.index)]);
        if (rightClick && !cursor_.empty() && !isDurable(cursor_.item))
            cursor_.count = 1;
        return true;
    }
    if (hit.kind == UiSlotKind::PlayerInventorySlot) {
        if(hit.index<0 || hit.index>=TotalSlots)return false;
        if(shiftClick && equipFromSlot(hit.index)) return true;
        clickStack(slots_[static_cast<std::size_t>(hit.index)], cursor_, rightClick);
        return true;
    }
    return false;
}
void Inventory::clickStack(ItemStack& slot, ItemStack& cursor, bool right) {
    normalize(slot);
    normalize(cursor);
    if (!right) {
        if (cursor.empty()) {
            cursor = slot;
            slot.clear();
        } else if (slot.empty()) {
            slot = cursor;
            cursor.clear();
        } else if (canMerge(slot, cursor)) {
            int n = std::min(cursor.count, maxStack(slot.item) - slot.count);
            slot.count += n;
            cursor.count -= n;
            normalize(cursor);
        } else
            std::swap(slot, cursor);
    } else {
        if (cursor.empty() && !slot.empty()) {
            int n = (slot.count + 1) / 2;
            cursor = slot;
            cursor.count = n;
            slot.count -= n;
            normalize(slot);
        } else if (!cursor.empty() && slot.empty()) {
            slot = cursor;
            slot.count = 1;
            --cursor.count;
            normalize(cursor);
        } else if (canMerge(slot, cursor) && slot.count < maxStack(slot.item)) {
            ++slot.count;
            --cursor.count;
            normalize(cursor);
        }
    }
}

bool Inventory::findCraftingMatch(bool table, ItemStack& out, std::vector<int>* used) const {
    const int grid = table ? 3 : 2;
    for (const Recipe& r : recipes()) {
        if ((r.table && !table) || r.w > grid || r.h > grid)
            continue;
        if (r.shapeless) {
            std::vector<int> slots;
            for (int y = 0; y < grid; ++y)
                for (int x = 0; x < grid; ++x)
                    if (!crafting_[static_cast<std::size_t>(y * 3 + x)].empty())
                        slots.push_back(y * 3 + x);
            int required = 0;
            for (int i = 0; i < r.w * r.h; ++i)
                required += !r.cells[static_cast<std::size_t>(i)].empty();
            if (static_cast<int>(slots.size()) != required)
                continue;
            std::function<bool(int, int)> assign = [&](int cell, int claimed) {
                if (cell == r.w * r.h)
                    return true;
                const Ingredient& ingredient = r.cells[static_cast<std::size_t>(cell)];
                if (ingredient.empty())
                    return assign(cell + 1, claimed);
                for (int i = 0; i < required; ++i)
                    if (!(claimed & (1 << i)) &&
                        ingredient.accepts(crafting_[static_cast<std::size_t>(slots[i])].item) &&
                        assign(cell + 1, claimed | (1 << i)))
                        return true;
                return false;
            };
            if (!assign(0, 0))
                continue;
            out = {r.output, r.count, maxDurability(r.output)};
            if (used) *used = slots;
            return true;
        }
        for (int oy = 0; oy <= grid - r.h; ++oy)
            for (int ox = 0; ox <= grid - r.w; ++ox)
                for (int mirror = 0; mirror < (r.allowMirror && r.w > 1 ? 2 : 1); ++mirror) {
                    bool ok = true;
                    std::vector<int> indices;
                    for (int y = 0; y < grid; ++y)
                        for (int x = 0; x < grid; ++x) {
                            Ingredient expected;
                            if (x >= ox && x < ox + r.w && y >= oy && y < oy + r.h) {
                                int rx = x - ox;
                                if (mirror)
                                    rx = r.w - 1 - rx;
                                expected = r.cells[(y - oy) * r.w + rx];
                            }
                            int ci = y * 3 + x;
                            const Item actual = crafting_[ci].empty() ? Item::None : crafting_[ci].item;
                            if (!expected.accepts(actual)) {
                                ok = false;
                                break;
                            }
                            if (!expected.empty())
                                indices.push_back(ci);
                        }
                    if (ok) {
                        out = {r.output, r.count, maxDurability(r.output)};
                        if (used)
                            *used = indices;
                        return true;
                    }
                }
    }
    out.clear();
    return false;
}
ItemStack Inventory::craftingOutput(bool table) const {
    ItemStack out;
    findCraftingMatch(table, out, nullptr);
    return out;
}
bool Inventory::takeCraftingOutput(bool table) {
    ItemStack out;
    std::vector<int> used;
    if (!findCraftingMatch(table, out, &used))
        return false;
    if (cursor_.empty())
        cursor_ = out;
    else if (canMerge(cursor_, out) && cursor_.count + out.count <= maxStack(out.item))
        cursor_.count += out.count;
    else
        return false;
    if(out.item>=Item::SurveyorCompass&&out.item<=Item::AncientExplorerTool)craftedRelicTools|=1U<<(int(out.item)-int(Item::SurveyorCompass));
    if(isCollectibleRelic(out.item))craftedRelicTools|=8U<<(int(out.item)-int(Item::SurveyorToken));
    for (int i : used) {
        --crafting_[i].count;
        normalize(crafting_[i]);
    }
    return true;
}

int Inventory::craftOutputToInventory(bool table) {
    int crafted = 0;
    for (int attempt = 0; attempt < 64; ++attempt) {
        ItemStack output;
        std::vector<int> used;
        if (!findCraftingMatch(table, output, &used))
            break;
        int capacity = 0;
        for (const ItemStack& stack : slots_) {
            if (stack.empty())
                capacity += maxStack(output.item);
            else if (canMerge(stack, output))
                capacity += maxStack(output.item) - stack.count;
        }
        if (capacity < output.count)
            break;
        for (int index : used) {
            --crafting_[static_cast<std::size_t>(index)].count;
            normalize(crafting_[static_cast<std::size_t>(index)]);
        }
        add(output.item, output.count, output.durability);
        if(output.item>=Item::SurveyorCompass&&output.item<=Item::AncientExplorerTool)craftedRelicTools|=1U<<(int(output.item)-int(Item::SurveyorCompass));
        if(isCollectibleRelic(output.item))craftedRelicTools|=8U<<(int(output.item)-int(Item::SurveyorToken));
        ++crafted;
    }
    return crafted;
}

bool Inventory::recipeCraftable(int recipeIndex, bool table) const {
    Inventory candidate = *this;
    return candidate.fillRecipe(recipeIndex, table, false);
}

bool Inventory::fillRecipe(int recipeIndex, bool table, bool maximize) {
    const auto& all = craftingRecipes();
    if (recipeIndex < 0 || recipeIndex >= static_cast<int>(all.size()))
        return false;
    const RecipeInfo& recipe = all[static_cast<std::size_t>(recipeIndex)];
    if ((recipe.table && !table) || recipe.w > (table ? 3 : 2) ||
        recipe.h > (table ? 3 : 2))
        return false;
    const int limit = maximize ? 64 : 1;
    const int grid = table ? 3 : 2;
    auto prepare = [&](Inventory& candidate, int craftCount) {
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 3; ++x) {
                const Ingredient ingredient = x < recipe.w && y < recipe.h
                    ? recipe.cells[static_cast<std::size_t>(y * recipe.w + x)] : Ingredient{};
                ItemStack& destination = candidate.crafting_[static_cast<std::size_t>(y * 3 + x)];
                if (x >= grid || y >= grid || ingredient.empty()) {
                    if (!destination.empty()) return false;
                    continue;
                }
                if (!destination.empty()) {
                    if (!ingredient.accepts(destination.item)) return false;
                    const int needed = std::max(0, craftCount - destination.count);
                    if (destination.count + needed > maxStack(destination.item) ||
                        !candidate.remove(destination.item, needed)) return false;
                    destination.count += needed;
                    continue;
                }
                Item chosen = Item::None;
                int available = 0;
                for (int itemIndex = static_cast<int>(Item::Grass);
                     itemIndex < static_cast<int>(Item::Count); ++itemIndex) {
                    const Item item = static_cast<Item>(itemIndex);
                    const int stock = candidate.count(item);
                    if (ingredient.accepts(item) && stock >= craftCount &&
                        stock > available && maxStack(item) >= craftCount) {
                        chosen = item;
                        available = stock;
                    }
                }
                if (chosen == Item::None || !candidate.remove(chosen, craftCount))
                    return false;
                destination = {chosen, craftCount, 0};
            }
        return candidate.craftingOutput(table).item == recipe.output;
    };

    Inventory best = *this;
    int bestCount = 0;
    if (!recipe.shapeless)
        for (int craftCount = limit; craftCount >= 1; --craftCount) {
            Inventory candidate = *this;
            if (prepare(candidate, craftCount)) {
                best = std::move(candidate);
                bestCount = craftCount;
                if (!maximize) { *this = std::move(best); return true; }
                break;
            }
        }

    Inventory base = *this;
    base.returnCraftingItems();
    bool returnedAll = true;
    for (const ItemStack& stack : base.crafting_)
        returnedAll &= stack.empty();
    if (returnedAll)
        for (int craftCount = limit; craftCount > bestCount; --craftCount) {
            Inventory candidate = base;
            if (prepare(candidate, craftCount)) {
                best = std::move(candidate);
                bestCount = craftCount;
                break;
            }
        }
    if (bestCount == 0) return false;
    *this = std::move(best);
    return true;
}

bool Inventory::shiftIngredientToCrafting(int playerSlot, int recipeIndex, bool table) {
    if (playerSlot < 0 || playerSlot >= TotalSlots)
        return false;
    const auto& all = craftingRecipes();
    if (recipeIndex < 0 || recipeIndex >= static_cast<int>(all.size()))
        return false;
    const RecipeInfo& recipe = all[static_cast<std::size_t>(recipeIndex)];
    if ((recipe.table && !table) || recipe.w > (table ? 3 : 2) ||
        recipe.h > (table ? 3 : 2))
        return false;
    ItemStack& source = slots_[static_cast<std::size_t>(playerSlot)];
    if (source.empty())
        return false;
    bool movedAny = false;
    // Seed every required cell before adding surplus to existing stacks. This makes
    // Shift-click useful for recipes with repeated ingredients (for example, tools).
    for (int y = 0; y < recipe.h; ++y) {
        for (int x = 0; x < recipe.w; ++x) {
            if (!recipe.cells[static_cast<std::size_t>(y * recipe.w + x)].accepts(source.item))
                continue;
            ItemStack& destination = crafting_[static_cast<std::size_t>(y * 3 + x)];
            if (!destination.empty())
                continue;
            destination = {source.item, 1, source.durability, source.identity};
            --source.count;
            movedAny = true;
            normalize(source);
            if (source.empty())
                return true;
        }
    }
    for (int y = 0; y < recipe.h; ++y) {
        for (int x = 0; x < recipe.w; ++x) {
            if (!recipe.cells[static_cast<std::size_t>(y * recipe.w + x)].accepts(source.item))
                continue;
            ItemStack& destination = crafting_[static_cast<std::size_t>(y * 3 + x)];
            if (destination.item != source.item)
                continue;
            const int moved = std::min(source.count, maxStack(source.item) - destination.count);
            if (moved <= 0)
                continue;
            destination.count += moved;
            source.count -= moved;
            movedAny = true;
            normalize(source);
            if (source.empty())
                return true;
        }
    }
    return movedAny;
}

bool Inventory::gatherMatchingToCursor() {
    if (cursor_.empty() || isDurable(cursor_.item))
        return false;
    const int capacity = maxStack(cursor_.item) - cursor_.count;
    if (capacity <= 0)
        return false;
    bool movedAny = false;
    auto gather = [&](ItemStack& stack) {
        if (!canMerge(stack, cursor_))
            return;
        const int moved = std::min(stack.count, maxStack(cursor_.item) - cursor_.count);
        cursor_.count += moved;
        stack.count -= moved;
        normalize(stack);
        movedAny = movedAny || moved > 0;
    };
    for (int i=0;i<TotalSlots;++i)
        if(!hotbarLocked(i))gather(slots_[i]);
    for (ItemStack& stack : crafting_)
        gather(stack);
    return movedAny;
}
bool Inventory::handleInventoryClick(
    double mx, double my, int w, int h, bool right, bool table, bool shift) {
    const UiHit hit = UiLayout::hit(
        table ? UiMode::CraftingTable : UiMode::Inventory, mx, my, w, h);
    auto quick = [&](int source, int first, int last) {
        if(hotbarLocked(source))return true;
        ItemStack moving = slots_[source];
        if (moving.empty())
            return true;
        if (!isDurable(moving.item))
            for (int i = first; i < last && moving.count; ++i)
                if (!hotbarLocked(i)&&canMerge(slots_[i], moving)) {
                    int n = std::min(moving.count, maxStack(moving.item) - slots_[i].count);
                    slots_[i].count += n;
                    moving.count -= n;
                }
        for (int i = first; i < last && moving.count; ++i)
            if (!hotbarLocked(i)&&slots_[i].empty()) {
                int n = std::min(moving.count, maxStack(moving.item));
                slots_[i] = moving;
                slots_[i].count = n;
                moving.count -= n;
            }
        slots_[source] = moving;
        normalize(slots_[source]);
        return true;
    };
    if (hit.kind == UiSlotKind::EquipmentSlot) return clickEquipment(hit.index,right,shift);
    if (hit.kind == UiSlotKind::CraftingOutput) {
        if (shift)
            craftOutputToInventory(table);
        else
            takeCraftingOutput(table);
        return true; // An empty/full output slot is still a UI click, not a world drop.
    }
    if (hit.kind == UiSlotKind::CraftingSlot) {
        if (shift) {
            ItemStack& stack = crafting_[static_cast<std::size_t>(hit.index)];
            moveExternalToInventory(stack);
            return true;
        }
        clickStack(crafting_[static_cast<std::size_t>(hit.index)], cursor_, right);
        return true;
    }
    if (hit.kind == UiSlotKind::PlayerInventorySlot) {
        if (shift && equipFromSlot(hit.index)) return true;
        if (shift)
            return hit.index >= HotbarSlots
                       ? quick(hit.index, 0, HotbarSlots)
                       : quick(hit.index, HotbarSlots, TotalSlots);
        clickStack(slots_[static_cast<std::size_t>(hit.index)], cursor_, right);
        return true;
    }
    return false;
}

bool Inventory::clickPlayerSlot(int index, bool rightClick) {
    if (index < 0 || index >= TotalSlots)
        return false;
    clickStack(slots_[static_cast<std::size_t>(index)], cursor_, rightClick);
    return true;
}

bool Inventory::clickExternalSlot(ItemStack& stack, bool rightClick, bool outputOnly) {
    normalize(stack);
    if (outputOnly) {
        if (stack.empty())
            return false;
        if (cursor_.empty()) {
            cursor_ = stack;
            stack.clear();
            return true;
        }
        if (canMerge(cursor_, stack) && cursor_.count + stack.count <= maxStack(stack.item)) {
            cursor_.count += stack.count;
            stack.clear();
            return true;
        }
        return false;
    }
    clickStack(stack, cursor_, rightClick);
    return true;
}

bool Inventory::moveExternalToInventory(ItemStack& stack) {
    if (stack.empty())
        return false;
    const int before = stack.count;
    for(int pass=0;pass<2;++pass)for(int i=0;i<TotalSlots&&stack.count>0;++i){
        if(hotbarLocked(i))continue;
        auto& target=slots_[i];if(pass==0?!canMerge(stack,target):!target.empty())continue;
        const int n=std::min(stack.count,maxStack(stack.item)-(target.empty()?0:target.count));
        if(n<=0)continue;if(target.empty()){target=stack;target.count=0;}target.count+=n;stack.count-=n;
    }
    normalize(stack);
    return stack.count != before;
}

bool Inventory::movePlayerToExternal(int index, ItemStack* stacks, int stackCount) {
    if (index < 0 || index >= TotalSlots || !stacks || stackCount <= 0)
        return false;
    if(hotbarLocked(index))return false;
    ItemStack& source = slots_[static_cast<std::size_t>(index)];
    if (source.empty())
        return false;
    const int before = source.count;
    if (!isDurable(source.item)) {
        for (int i = 0; i < stackCount && source.count > 0; ++i) {
            if (!canMerge(stacks[i], source))
                continue;
            const int moved = std::min(source.count, maxStack(source.item) - stacks[i].count);
            stacks[i].count += moved;
            source.count -= moved;
        }
    }
    for (int i = 0; i < stackCount && source.count > 0; ++i) {
        if (!stacks[i].empty())
            continue;
        const int moved = std::min(source.count, maxStack(source.item));
        stacks[i] = source;
        stacks[i].count = moved;
        source.count -= moved;
    }
    normalize(source);
    return source.count != before;
}
ItemStack Inventory::takeCursor(bool one) {
    ItemStack r;
    if (cursor_.empty())
        return r;
    if (one) {
        r = cursor_;
        r.count = 1;
        --cursor_.count;
        normalize(cursor_);
    } else {
        r = cursor_;
        cursor_.clear();
    }
    return r;
}
ItemStack Inventory::takeSelected(bool entireStack) {
    return takeSlot(selectedSlot_,entireStack);
}
ItemStack Inventory::takeGuiDrop(const UiHit& hit, bool entireStack) {
    if(!cursor_.empty()) return takeCursor(!entireStack);
    if(hit.kind==UiSlotKind::EquipmentSlot) return takeEquipment(hit.index,entireStack);
    return hit.kind==UiSlotKind::PlayerInventorySlot ? takeSlot(hit.index,entireStack) : ItemStack{};
}
ItemStack Inventory::takeSlot(int index, bool entireStack) {
    if(index<0 || index>=TotalSlots) return {};
    ItemStack& selected = slots_[static_cast<std::size_t>(index)];
    if (selected.empty())
        return {};
    ItemStack dropped = selected;
    if (entireStack) {
        selected.clear();
    } else {
        dropped.count = 1;
        --selected.count;
        normalize(selected);
    }
    return dropped;
}
void Inventory::returnCraftingItems() {
    for (auto& s : crafting_)
        if (!s.empty()) {
            int left = add(s.item, s.count, s.durability, s.identity);
            s.count = left;
            normalize(s);
        }
}
bool Inventory::save(const std::string& p, std::uint32_t seed) const {
    if(hotbarLocks_>511)return false;
    if(selectedSlot_<0 || selectedSlot_>=9)return false;
    for(const auto& s:slots_)if(!SaveValidation::stack(s))return false;
    for(const auto& s:crafting_)if(!SaveValidation::stack(s))return false;
    if(!SaveValidation::stack(cursor_))return false;
    for(int i=0;i<EquipmentSlots;++i)if(!SaveValidation::stack(equipment_[i]) || (!equipment_[i].empty() && i<4 && armorSlot(equipment_[i].item)!=i))return false;
    return SaveFile::write(p, std::ios::binary, [&](std::ofstream& f) {
    f.write(InventoryMagic, 8);
    wr(f, seed);
    wr(f, selectedSlot_);
    auto ws = [&](const ItemStack& s) {
        std::uint16_t i = itemDefinition(s.item).saveId;
        std::int16_t c = static_cast<std::int16_t>(s.count),
                     d = static_cast<std::int16_t>(s.durability);
        return wr(f, i) && wr(f, c) && wr(f, d) && wr(f, s.identity);
    };
    for (const auto& s : slots_)
        if (!ws(s))
            return false;
    for (const auto& s : crafting_)
        if (!ws(s))
            return false;
    if(!ws(cursor_)) return false;
    for(const auto& stack:equipment_) if(!ws(stack)) return false;
    if(!wr(f,hotbarLocks_))return false;
    return true;
    });
}
bool Inventory::load(const std::string& p, std::uint32_t seed) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        return false;
    Inventory loaded;
    char m[8]{};
    std::uint32_t stored = 0;
    f.read(m, 8);
    const char legacy[8]={'V','X','I','N','V','4','\0','\0'};
    const bool old=std::memcmp(m,legacy,8)==0;
    const bool v5=std::memcmp(m,"VXINV5\0",8)==0;
    const bool v6=std::memcmp(m,"VXINV6\0",8)==0;
    const bool v7=std::memcmp(m,"VXINV7\0",8)==0;
    if ((!old && !v5 && !v6 && !v7 && std::memcmp(m, InventoryMagic, 8)) || !rd(f, stored) || stored != seed ||
        !rd(f, loaded.selectedSlot_))
        return false;
    auto rs = [&](ItemStack& s) {
        std::uint16_t i=0;
        std::int16_t c, d;
        Item loadedItem = Item::None;
        if (!f.read(reinterpret_cast<char*>(&i),old||v5||v6?1:2) || !rd(f, c) || !rd(f, d) || ((old||v5||v6) && i>=206) || !itemFromSaveId(i, loadedItem))
            return false;
        s = {loadedItem, c, d};
        if(!old && !v5 && !rd(f,s.identity)) return false;
        return SaveValidation::stack(s);
    };
    for (auto& s : loaded.slots_)
        if (!rs(s))
            return false;
    for (auto& s : loaded.crafting_)
        if (!rs(s))
            return false;
    if (!rs(loaded.cursor_))
        return false;
    for(int i=0;i<EquipmentSlots;++i) {
        loaded.equipment_[i].clear();
        if(!old && (!rs(loaded.equipment_[i]) || (!loaded.equipment_[i].empty() &&
            (i<4 && armorSlot(loaded.equipment_[i].item)!=i)))) return false;
    }
    if(!old&&!v5&&!v6&&!v7 && (!rd(f,loaded.hotbarLocks_) || loaded.hotbarLocks_>511))return false;
    if(loaded.selectedSlot_<0 || loaded.selectedSlot_>=9 || f.peek()!=std::char_traits<char>::eof())return false;
    loaded.selectSlot(loaded.selectedSlot_);
    *this=loaded;
    return true;
}
bool Inventory::runCraftingSelfTest(std::string& report) {
    Inventory inventory;
    for(const auto& slot:inventory.slots_) if(!slot.empty()) {report="Starter inventory not empty";return false;}
    inventory.add(Item::Stone,3);
    const auto single=inventory.takeSelected(false),entire=inventory.takeSelected(true);
    if(single.count!=1 || entire.count!=2 || !inventory.selectedStack().empty()) {report="Drop quantity/slot removal";return false;}
    inventory.add(Item::Stone,3);
    const auto rect=UiLayout::playerSlot(UiMode::Creative,0,1280,720);
    const auto hit=UiLayout::hit(UiMode::Creative,rect.x+2,rect.y+2,1280,720,creativeCatalog().size());
    if(inventory.takeGuiDrop(hit,false).count!=1 || inventory.selectedStack().count!=2 ||
       inventory.takeGuiDrop(hit,true).count!=2 || !inventory.selectedStack().empty()) {report="Creative GUI slot drop";return false;}
    inventory.setCreativeCursor(Item::Stone);
    if(inventory.takeGuiDrop({},false).count!=1 || inventory.takeGuiDrop({},true).count!=63 ||
       !inventory.cursorStack().empty() || !inventory.takeGuiDrop({UiSlotKind::CreativeItem,0},true).empty()) {report="GUI cursor/catalog distinction";return false;}
    inventory.clear();
    auto test = [&](bool table,
                    std::initializer_list<std::pair<int, Item>> ingredients,
                    Item expected,
                    int expectedCount = 1) {
        for (ItemStack& stack : inventory.crafting_)
            stack.clear();
        inventory.cursor_.clear();
        for (const auto& ingredient : ingredients)
            inventory.crafting_[ingredient.first] = {ingredient.second, 1, 0};
        const ItemStack output = inventory.craftingOutput(table);
        if (output.item != expected || output.count != expectedCount ||
            !inventory.takeCraftingOutput(table))
            return false;
        for (const auto& ingredient : ingredients)
            if (!inventory.crafting_[ingredient.first].empty())
                return false;
        return true;
    };

    const bool ok =
        test(false, {{0, Item::Log}}, Item::Planks, 4) &&
        test(false, {{0, Item::BirchLog}}, Item::BirchPlanks, 4) &&
        test(false,
             {{0, Item::Planks}, {1, Item::Planks}, {3, Item::Planks}, {4, Item::Planks}},
             Item::CraftingTable) &&
        test(false,
             {{0, Item::StoneBricks}, {4, Item::Vine}},
             Item::MossyStoneBricks,
             1) &&
        test(true,
             {{0, Item::Planks},
              {1, Item::Planks},
              {2, Item::Planks},
              {4, Item::Stick},
              {7, Item::Stick}},
             Item::WoodPickaxe) &&
        test(true,
             {{0, Item::IronIngot},
              {1, Item::IronIngot},
              {2, Item::IronIngot},
              {4, Item::Stick},
              {7, Item::Stick}},
             Item::IronPickaxe) &&
        test(true,
             {{0, Item::Cobblestone},
              {1, Item::Cobblestone},
              {2, Item::Cobblestone},
              {3, Item::Cobblestone},
              {5, Item::Cobblestone},
              {6, Item::Cobblestone},
              {7, Item::Cobblestone},
              {8, Item::Cobblestone}},
             Item::Furnace) &&
        test(true,
             {{0, Item::Planks},
              {1, Item::Planks},
              {2, Item::Planks},
              {3, Item::Planks},
              {5, Item::Planks},
              {6, Item::Planks},
              {7, Item::Planks},
              {8, Item::Planks}},
             Item::Chest) &&
        test(true,
             {{0, Item::Diamond},
              {1, Item::Diamond},
              {2, Item::Diamond},
              {4, Item::Stick},
              {7, Item::Stick}},
             Item::DiamondPickaxe) &&
        test(true,
             {{1, Item::GoldIngot}, {4, Item::GoldIngot}, {7, Item::Stick}},
             Item::GoldSword) &&
        test(true,
             {{0, Item::Stick},
              {2, Item::Stick},
              {3, Item::Stick},
              {4, Item::Stick},
              {5, Item::Stick},
              {6, Item::Stick},
              {8, Item::Stick}},
             Item::Ladder,
             3) &&
        test(true,
             {{0, Item::Planks},
              {1, Item::Planks},
              {3, Item::Planks},
              {4, Item::Planks},
              {6, Item::Planks},
              {7, Item::Planks}},
             Item::WoodenDoor,
             3) &&
        test(true, {{3, Item::Wheat}, {4, Item::Wheat}, {5, Item::Wheat}}, Item::Bread);
    int plankRecipe = -1;
    int pickaxeRecipe = -1;
    for (int index = 0; index < static_cast<int>(craftingRecipes().size()); ++index) {
        const Item output = craftingRecipes()[static_cast<std::size_t>(index)].output;
        if (output == Item::Planks) plankRecipe = index;
        if (output == Item::WoodPickaxe) pickaxeRecipe = index;
    }
    Inventory fastCraft;
    fastCraft.clear();
    fastCraft.add(Item::Log, 3);
    bool improved = plankRecipe >= 0 && pickaxeRecipe >= 0 &&
                    fastCraft.recipeCraftable(plankRecipe, false) &&
                    !fastCraft.recipeCraftable(pickaxeRecipe, false) &&
                    fastCraft.fillRecipe(plankRecipe, false, true) &&
                    fastCraft.craftSlot(0).count == 3 &&
                    fastCraft.craftOutputToInventory(false) == 3 &&
                    fastCraft.count(Item::Planks) == 12 &&
                    fastCraft.craftSlot(0).empty();
    fastCraft.clear();
    improved = improved && !fastCraft.fillRecipe(plankRecipe, false, false);
    for (ItemStack& stack : fastCraft.slots_)
        stack = {Item::Stone, 64, 0};
    fastCraft.crafting_[0] = {Item::Log, 2, 0};
    improved = improved && fastCraft.craftOutputToInventory(false) == 0 &&
               fastCraft.crafting_[0].count == 2;
    fastCraft.clear();
    fastCraft.slots_[0] = {Item::Planks, 3, 0};
    fastCraft.slots_[1] = {Item::Stick, 2, 0};
    improved = improved && fastCraft.shiftIngredientToCrafting(0, pickaxeRecipe, true) &&
               fastCraft.shiftIngredientToCrafting(1, pickaxeRecipe, true) &&
               fastCraft.crafting_[0].count == 1 &&
               fastCraft.crafting_[1].count == 1 &&
               fastCraft.crafting_[2].count == 1 &&
               fastCraft.crafting_[4].count == 1 &&
               fastCraft.crafting_[7].count == 1 &&
               fastCraft.craftingOutput(true).item == Item::WoodPickaxe;
    fastCraft.clear();
    fastCraft.cursor_ = {Item::Diamond, 2, 0};
    const UiRect emptyOutput = UiLayout::craftingOutput(1280, 720);
    improved = improved && fastCraft.handleInventoryClick(
                    emptyOutput.x + 22, emptyOutput.y + 22, 1280, 720,
                    false, false, true) &&
               fastCraft.cursor_.item == Item::Diamond && fastCraft.cursor_.count == 2;
    const std::array<Item, 5> materials = {Item::Planks, Item::Cobblestone,
        Item::IronIngot, Item::GoldIngot, Item::Diamond};
    const std::array<Item, 5> picks = {Item::WoodPickaxe, Item::StonePickaxe,
        Item::IronPickaxe, Item::GoldPickaxe, Item::DiamondPickaxe};
    const std::array<Item, 5> axes = {Item::WoodAxe, Item::StoneAxe,
        Item::IronAxe, Item::GoldAxe, Item::DiamondAxe};
    const std::array<Item, 5> shovels = {Item::WoodShovel, Item::StoneShovel,
        Item::IronShovel, Item::GoldShovel, Item::DiamondShovel};
    const std::array<Item, 5> swords = {Item::WoodSword, Item::StoneSword,
        Item::IronSword, Item::GoldSword, Item::DiamondSword};
    for (std::size_t i = 0; i < materials.size(); ++i) {
        const Item m = materials[i];
        improved &= test(true, {{0,m},{1,m},{2,m},{4,Item::Stick},{7,Item::Stick}}, picks[i]);
        improved &= test(true, {{0,m},{1,m},{3,m},{4,Item::Stick},{7,Item::Stick}}, axes[i]);
        improved &= test(true, {{1,m},{2,m},{4,Item::Stick},{5,m},{7,Item::Stick}}, axes[i]);
        improved &= test(true, {{1,m},{4,Item::Stick},{7,Item::Stick}}, shovels[i]);
        improved &= test(true, {{1,m},{4,m},{7,Item::Stick}}, swords[i]);
    }
    improved &= test(false, {{0,Item::Coal},{3,Item::Stick}}, Item::Torch, 4);
    improved &= test(true, {{4,Item::BirchPlanks},{5,Item::Planks},
        {7,Item::Planks},{8,Item::BirchPlanks}}, Item::CraftingTable);
    improved &= test(true, {{3,Item::Stone},{4,Item::Stone},{5,Item::Stone}},
        Item::StoneSlab, 6);
    improved &= test(true, {{3,Item::BirchPlanks},{4,Item::Planks},
        {5,Item::BirchPlanks}}, Item::WoodenSlab, 6);
    improved &= test(false, {{0,Item::Vine},{4,Item::Cobblestone}}, Item::MossyCobblestone, 1);
    improved &= test(false, {{0,Item::Cobblestone},{4,Item::Diorite}},
        Item::Andesite, 2);
    fastCraft.clear();
    for (int slot : {0,1,2,3,5,6,7,8})
        fastCraft.crafting_[static_cast<std::size_t>(slot)] = {Item::Cobblestone, 1, 0};
    improved &= fastCraft.craftingOutput(true).item == Item::Furnace &&
                fastCraft.craftingOutput(false).empty();
    fastCraft.crafting_[4] = {Item::Cobblestone, 1, 0};
    improved &= fastCraft.craftingOutput(true).empty();
    fastCraft.crafting_[4].clear();
    fastCraft.crafting_[0] = {Item::Stone, 1, 0};
    improved &= fastCraft.craftingOutput(true).empty();
    fastCraft.crafting_[0].clear();
    improved &= fastCraft.craftingOutput(true).empty();
    fastCraft.clear();
    fastCraft.add(Item::Planks, 16);
    fastCraft.add(Item::BirchPlanks, 16);
    int chestRecipe = -1;
    for (int i = 0; i < static_cast<int>(craftingRecipes().size()); ++i)
        if (craftingRecipes()[static_cast<std::size_t>(i)].output == Item::Chest)
            chestRecipe = i;
    improved &= chestRecipe >= 0 && fastCraft.recipeCraftable(chestRecipe, true) &&
                !fastCraft.recipeCraftable(chestRecipe, false) &&
                fastCraft.fillRecipe(chestRecipe, true, true) &&
                fastCraft.craftSlot(0).count == 4 &&
                fastCraft.craftingOutput(true).item == Item::Chest &&
                fastCraft.craftOutputToInventory(true) == 4 &&
                fastCraft.count(Item::Chest) == 4 &&
                fastCraft.count(Item::Planks) == 0 &&
                fastCraft.count(Item::BirchPlanks) == 0;
    fastCraft.clear();
    fastCraft.add(Item::BirchPlanks, 8);
    improved &= fastCraft.fillRecipe(chestRecipe, true, false) &&
                fastCraft.craftingOutput(true).item == Item::Chest;
    fastCraft.crafting_[4] = {Item::Stone, 1, 0};
    const int before = fastCraft.count(Item::BirchPlanks);
    improved &= fastCraft.fillRecipe(chestRecipe, true, false) &&
                fastCraft.count(Item::BirchPlanks) == before &&
                fastCraft.count(Item::Stone) == 1 &&
                fastCraft.crafting_[4].empty();
    int furnaceRecipe = -1;
    for (int i = 0; i < static_cast<int>(craftingRecipes().size()); ++i)
        if (craftingRecipes()[static_cast<std::size_t>(i)].output == Item::Furnace)
            furnaceRecipe = i;
    fastCraft.clear();
    for (ItemStack& stack : fastCraft.slots_)
        stack = {Item::Stone, 64, 0};
    fastCraft.slots_[0] = {Item::Cobblestone, 1, 0};
    for (int slot : {1,2,3,5,6,7,8})
        fastCraft.crafting_[static_cast<std::size_t>(slot)] = {Item::Cobblestone, 1, 0};
    improved &= furnaceRecipe >= 0 && fastCraft.recipeCraftable(furnaceRecipe, true) &&
                fastCraft.fillRecipe(furnaceRecipe, true, false) &&
                fastCraft.craftingOutput(true).item == Item::Furnace &&
                fastCraft.count(Item::Cobblestone) == 0 &&
                fastCraft.crafting_[1].count == 1;
    fastCraft.crafting_[4] = {Item::Stone, 1, 0};
    improved &= !fastCraft.fillRecipe(furnaceRecipe, true, false) &&
                fastCraft.crafting_[4].item == Item::Stone;
    improved &= blockToItem(Block::Stone) == Item::Cobblestone &&
                smeltingResult(Item::Cobblestone) == Item::Stone &&
                smeltingResult(Item::Sand) == Item::Glass &&
                smeltingResult(Item::IronOre) == Item::IronIngot &&
                smeltingResult(Item::GoldOre) == Item::GoldIngot &&
                smeltingResult(Item::CopperOre) == Item::CopperIngot &&
                smeltingResult(Item::RawBeef) == Item::CookedBeef &&
                smeltingResult(Item::RawPork) == Item::CookedPork &&
                smeltingResult(Item::RawMutton) == Item::CookedMutton;
    // Every authoritative recipe must work manually and through book autofill,
    // including repeated shapeless ingredients and compression output counts.
    std::string recipeFailures;
    for (std::size_t index = 0; index < craftingRecipes().size(); ++index) {
        const RecipeInfo& definition = craftingRecipes()[index];
        const bool singleIngredient=std::any_of(definition.cells.begin(),definition.cells.end(),[](const Ingredient& i){return !i.empty()&&i.group==IngredientGroup::None&&Inventory::maxStack(i.item)==1;});
        Inventory manual;
        Inventory book;
        manual.clear(); book.clear();
        for (int y = 0; y < definition.h; ++y) {
            for (int x = 0; x < definition.w; ++x) {
                const Ingredient ingredient = definition.cells[static_cast<std::size_t>(y * definition.w + x)];
                if (ingredient.empty()) continue;
                constexpr Item planks[]={Item::Planks,Item::BirchPlanks,Item::SprucePlanks,
                    Item::JunglePlanks,Item::AcaciaPlanks,Item::DarkOakPlanks};
                const Item item = ingredient.group == IngredientGroup::Planks
                    ? planks[(x+y*definition.w)%6]
                    : ingredient.group == IngredientGroup::Logs ? Item::Log : ingredient.item;
                manual.crafting_[static_cast<std::size_t>(y * 3 + x)] = {item, singleIngredient?1:2, Inventory::maxDurability(item)};
                book.add(item, 2);
            }
        }
        const ItemStack output = manual.craftingOutput(true);
        bool recipePassed = output.item == definition.output && output.count == definition.count;
        if (definition.w > 2 || definition.h > 2)
            recipePassed &= manual.craftingOutput(false).item != definition.output &&
                            !book.recipeCraftable(static_cast<int>(index), false);
        else
            recipePassed &= manual.craftingOutput(false).item == definition.output;
        recipePassed &= book.recipeCraftable(static_cast<int>(index), true) &&
                        book.fillRecipe(static_cast<int>(index), true, true);
        recipePassed &= book.craftingOutput(true).item == definition.output &&
                        book.craftingOutput(true).count == definition.count;
        const int crafted = book.craftOutputToInventory(true);
        recipePassed &= crafted == (singleIngredient?1:2) && book.count(definition.output) == definition.count * (singleIngredient?1:2);
        if(singleIngredient){
            // Equipment ingredients cannot form illegal two-tool grid stacks.
            // Still verify two outputs and exact conservation via two autofills.
            recipePassed &= book.fillRecipe(int(index),true,true)&&book.craftOutputToInventory(true)==1&&book.count(definition.output)==definition.count*2;
        }
        if (!recipePassed) {
            report = "recipe/book/batch regression: " + itemDefinition(definition.output).displayName +
                " manual " + std::to_string(static_cast<int>(output.item)) + "/" + std::to_string(output.count) +
                " crafted " + std::to_string(crafted) + " stored " + std::to_string(book.count(definition.output));
            recipeFailures+=report+"; ";
        }
    }
    if(!recipeFailures.empty()){report=std::move(recipeFailures);return false;}
    improved &= test(false, {{0,Item::Charcoal},{3,Item::Stick}}, Item::Torch, 4) &&
                smeltingResult(Item::ClayBall) == Item::Brick &&
                smeltingResult(Item::Log) == Item::Charcoal &&
                smeltingResult(Item::BirchLog) == Item::Charcoal &&
                smeltingResult(Item::RawMeat) == Item::CookedBeef &&
                furnaceFuelSeconds(Item::Charcoal) == furnaceFuelSeconds(Item::Coal) &&
                furnaceFuelSeconds(Item::CoalBlock) == 10 * furnaceFuelSeconds(Item::Coal);
    report = ok && improved
                 ? "2x2/3x3 recipes, shifted shapes, tools/mirrors, material groups, autofill, batch output, invalid ingredients, and full inventory passed"
                 : "crafting regression";
    return ok && improved;
}

const std::vector<Item>& creativeCatalog() {
    static const std::vector<Item> catalog = [] {
        std::vector<Item> result;
        for (int value = static_cast<int>(Item::Grass);
             value < static_cast<int>(Item::Count);
             ++value) {
            result.push_back(static_cast<Item>(value));
        }
        return result;
    }();
    return catalog;
}
Block itemToBlock(Item i) { return itemDefinition(i).placedBlock; }
Item blockToItem(Block b) {
    return blockDefinition(b).drop;
}
bool isTool(Item i) {
    return itemDefinition(i).tool != ToolKind::None;
}
bool isSword(Item i) {
    return itemDefinition(i).tool == ToolKind::Sword;
}
bool canHarvestBlock(Item i, Block block) {
    const int requiredTier = blockDefinition(block).requiredHarvestTier;
    return requiredTier == 0 || (pick(i) && tier(i) >= requiredTier);
}
Item smeltingResult(Item item) { return itemDefinition(item).smeltedItem; }
bool isFood(Item i) {
    return itemDefinition(i).foodValue > 0.0f;
}
float foodValue(Item i) {
    return itemDefinition(i).foodValue;
}
float attackDamage(Item i) {
    return itemDefinition(i).attackDamage;
}
float attackCooldown(Item i) {
    return itemDefinition(i).attackCooldown;
}
float blockHardness(Block b) {
    return blockDefinition(b).hardness;
}
float toolBreakMultiplier(Item i, Block b) {
    const ItemDefinition& item = itemDefinition(i);
    if (item.tier == 0 || item.tool != blockDefinition(b).correctTool)
        return 1.0f;
    if (i == Item::GoldPickaxe || i == Item::GoldAxe || i == Item::GoldShovel)
        return 9.0f;
    return 2.0f + item.tier * 1.5f;
}
glm::vec3 itemColor(Item i) {
    switch (i) {
    case Item::Grass:
        return {.35f, .72f, .25f};
    case Item::Dirt:
        return {.48f, .31f, .16f};
    case Item::Stone:
        return glm::vec3(.5f);
    case Item::Sand:
        return {.86f, .78f, .48f};
    case Item::Log:
        return {.42f, .25f, .1f};
    case Item::Leaves:
        return {.2f, .62f, .18f};
    case Item::Water:
        return {.15f, .42f, .9f};
    case Item::CoalOre:
        return glm::vec3(.18f);
    case Item::IronOre:
        return {.72f, .57f, .45f};
    case Item::GoldOre:
        return {1, .75f, .12f};
    case Item::CopperOre:
        return {.76f, .38f, .2f};
    case Item::DiamondOre:
        return {.15f, .9f, .9f};
    case Item::Planks:
        return {.68f, .47f, .22f};
    case Item::Stick:
        return {.5f, .3f, .12f};
    case Item::CraftingTable:
        return {.62f, .39f, .18f};
    case Item::Torch:
        return {1, .68f, .1f};
    case Item::Seeds:
        return {.38f, .65f, .15f};
    case Item::Wheat:
        return {.92f, .74f, .18f};
    case Item::Bread:
        return {.82f, .52f, .16f};
    case Item::RawMeat:
    case Item::RawBeef:
        return {.8f, .16f, .18f};
    case Item::RawPork:
        return {.95f, .48f, .52f};
    case Item::Wool:
        return glm::vec3(.92f);
    case Item::CookedBeef:
        return {.42f, .18f, .10f};
    case Item::CookedPork:
    case Item::CookedMutton:
        return {.72f, .38f, .25f};
    case Item::Cobblestone:
    case Item::StoneBricks:
    case Item::StoneSlab:
    case Item::Furnace:
        return {.48f, .49f, .51f};
    case Item::Bricks:
        return {.66f, .27f, .18f};
    case Item::Glass:
        return {.66f, .88f, .94f};
    case Item::Gravel:
        return {.43f, .42f, .42f};
    case Item::Clay:
        return {.48f, .53f, .63f};
    case Item::Snow:
    case Item::SnowBlock:
        return {.93f, .97f, 1.0f};
    case Item::BirchPlanks:
        return {.78f, .68f, .45f};
    case Item::BirchLog:
        return {.82f, .80f, .68f};
    case Item::BirchLeaves:
        return {.32f, .68f, .24f};
    case Item::Cactus:
        return {.18f, .52f, .16f};
    case Item::Bookshelf:
        return {.55f, .31f, .16f};
    case Item::WoodenDoor:
    case Item::WoodenSlab:
        return {.64f, .43f, .20f};
    case Item::Coal:
        return {.10f, .10f, .12f};
    case Item::IronIngot:
        return {.82f, .83f, .84f};
    case Item::GoldIngot:
        return {1.0f, .76f, .14f};
    case Item::Diamond:
        return {.18f, .92f, .92f};
    case Item::CopperIngot:
        return {.82f, .38f, .20f};
    case Item::Apple:
        return {.86f, .10f, .10f};
    case Item::Leather:
        return {.52f, .25f, .10f};
    case Item::RawMutton:
        return {.82f, .22f, .25f};
    case Item::Granite:
        return {.59f, .42f, .38f};
    case Item::Diorite:
        return {.78f, .77f, .73f};
    case Item::Andesite:
        return {.45f, .47f, .48f};
    case Item::MossyCobblestone:
    case Item::MossyStoneBricks:
        return {.35f, .48f, .28f};
    case Item::Ice:
        return {.55f, .82f, .95f};
    case Item::Mud:
        return {.30f, .20f, .13f};
    case Item::TallGrass:
        return {.28f, .67f, .16f};
    case Item::RedFlower:
        return {.90f, .16f, .12f};
    case Item::YellowFlower:
        return {.96f, .78f, .10f};
    case Item::Ladder:
    case Item::Chest:
        return {.60f, .38f, .16f};
    default:
        return isTool(i) ? glm::vec3(.72f) : glm::vec3(.7f);
    }
}

SurvivalWorld::SurvivalWorld(std::uint32_t seed) : seed_(seed) {}
bool SurvivalWorld::isBillboard(AnimalType type) {
    const auto id = static_cast<std::uint8_t>(type);
    return id >= 6 && id < 6 + BillboardMobCount;
}
std::size_t SurvivalWorld::billboardIndex(AnimalType type) {
    return static_cast<std::uint8_t>(type) - 6;
}
SurvivalWorld::AnimalType SurvivalWorld::billboardType(std::size_t index) {
    return static_cast<AnimalType>(6 + index);
}
std::string SurvivalWorld::mobName(int index) const {
    if (index < 0 || index >= static_cast<int>(animals_.size())) return {};
    const auto type = animals_[index].type;
    if (isBillboard(type)) return billboardMobName(billboardIndex(type));
    switch (type) {
    case AnimalType::Cow: return "Cow";
    case AnimalType::Pig: return "Pig";
    case AnimalType::Sheep: return "Sheep";
    case AnimalType::Chicken: return "Chicken";
    case AnimalType::Villager: return "Villager";
    case AnimalType::Pillager: return "Pillager";
    default: return {};
    }
}
std::int64_t SurvivalWorld::chunkKey(int x, int z) {
    return static_cast<std::int64_t>((std::uint64_t(std::uint32_t(x)) << 32) | std::uint32_t(z));
}
bool SurvivalWorld::spawnDrop(const glm::vec3& p,
                              Item item,
                              int amount,
                              int durability,
                              const glm::vec3& velocity,
                              float pickupDelay, std::uint32_t identity) {
    if (item == Item::None || item>=Item::Count || amount<=0 || !SaveValidation::position(p) || !SaveValidation::velocity(velocity) || !std::isfinite(pickupDelay))return false;
    const int limit=Inventory::maxStack(item);
    if(limit<=0 || (std::uint64_t(amount)+limit-1)/limit+ drops_.size()>SaveValidation::MaxDrops)return false;
    Drop d;
    d.position = p;
    d.velocity = velocity;
    d.stack = {item,
               amount,
               isDurable(item) ? (durability < 0 ? Inventory::maxDurability(item) : durability) : 0,identity};
    d.pickupDelay = std::max(0.0f, pickupDelay);
    d.stack.count=std::min(amount,limit);
    if(!SaveValidation::stack(d.stack))return false;
    while(amount>0){d.stack.count=std::min(amount,limit);drops_.push_back(d);amount-=d.stack.count;}
    return true;
}
void SurvivalWorld::spawnExperience(const glm::vec3& p, int amount) {
    int n = std::max(1, amount / 2);
    for (int i = 0; i < n; ++i)
        experienceOrbs_.push_back({p + glm::vec3((i % 3 - .8f) * .12f, .2f, (i % 2 - .5f) * .15f),
                                   {0, .7f, 0},
                                   std::max(1, amount / n),
                                   0});
}
void SurvivalWorld::spawnStructureMob(const glm::ivec3& position, bool hostile) {
    const std::uint64_t id = structureMobMarkerId(
        position.x, position.y, position.z, hostile);
    if(animals_.size()>=SaveValidation::MaxMobs||spawnedStructureMarkers_.size()>=SaveValidation::MaxMarkers)return;
    if (!spawnedStructureMarkers_.insert(id).second)
        return;
    Animal animal;
    animal.type = hostile ? AnimalType::Pillager : AnimalType::Villager;
    animal.position = glm::vec3(position) + glm::vec3(0.5f, 0.01f, 0.5f);
    animal.home = animal.position;
    animal.health = hostile ? 14.0f : 20.0f;
    animal.persistent = true;
    animal.thinkTimer = 0.5f;
    animals_.push_back(animal);
}
bool SurvivalWorld::summonMob(const std::string& name, const glm::vec3& position) {
    if(!SaveValidation::position(position) || animals_.size()>=SaveValidation::MaxMobs)return false;
    std::string normalized = name;
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    Animal mob;
    if (normalized == "cow") mob.type = AnimalType::Cow;
    else if (normalized == "pig") mob.type = AnimalType::Pig;
    else if (normalized == "sheep") mob.type = AnimalType::Sheep;
    else if (normalized == "chicken") {mob.type = AnimalType::Chicken;mob.health=4;}
    else if (normalized == "villager") mob.type = AnimalType::Villager;
    else if (normalized == "pillager") mob.type = AnimalType::Pillager;
    else {
        bool found = false;
        const auto& definitions = billboardMobDefinitions();
        for (std::size_t i = 0; i < definitions.size(); ++i) {
            std::string candidate = definitions[i].name;
            std::transform(candidate.begin(), candidate.end(), candidate.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (candidate == normalized) {
                mob.type = billboardType(i);
                mob.health = definitions[i].health;
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    mob.position = position;
    mob.home = position;
    mob.persistent = true;
    mob.thinkTimer = 0.5f;
    if (mob.type == AnimalType::Villager) mob.health = 20.0f;
    else if (mob.type == AnimalType::Pillager) mob.health = 14.0f;
    animals_.push_back(mob);
    return true;
}
void SurvivalWorld::spawnBillboardPreview(const glm::vec3& origin,
                                          const glm::vec3& forward) {
    glm::vec2 horizontal(forward.x, forward.z);
    if (glm::dot(horizontal, horizontal) < .01f) horizontal = {0.0f, -1.0f};
    horizontal = glm::normalize(horizontal);
    const glm::vec2 side(-horizontal.y, horizontal.x);
    for (std::size_t index = 0; index < BillboardMobCount; ++index) {
        Animal mob;
        mob.type = billboardType(index);
        mob.position = origin + glm::vec3(horizontal.x * 6.0f + side.x * (index - 1.5f) * 1.4f,
                                          0.0f,
                                          horizontal.y * 6.0f + side.y * (index - 1.5f) * 1.4f);
        mob.home = mob.position;
        mob.health = billboardMobDefinitions()[index].health;
        mob.thinkTimer = 8.0f;
        animals_.push_back(mob);
    }
}
void SurvivalWorld::spawnNearbyAnimals(World& world, const glm::vec3& playerPosition,
                                       float daylight) {
    // One bounded batch every five seconds; eight extra nighttime candidates
    // use the same hostile roll as the base sixteen. Expected hostile attempts
    // rise from 16*.52 to 24*.52 (1.5x), without changing passive attempts.
    const float maximumDistance = std::min(
        112.0f, static_cast<float>(world.simulationDistance() * CHUNK_SIZE - 5));
    if (maximumDistance <= 25.0f)
        return;
    std::mt19937 random(seed_ ^ (++spawnSequence_ * 0x9e3779b9U));
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::array<double, BillboardMobCount> billboardWeights{};
    for (std::size_t index = 0; index < BillboardMobCount; ++index)
        billboardWeights[index] = billboardMobDefinitions()[index].spawnWeight;
    std::discrete_distribution<std::size_t> billboardChoice(
        billboardWeights.begin(), billboardWeights.end());
    int passiveCount = 0;
    int hostileCount = 0;
    for (const Animal& animal : animals_) {
        if (animal.deathTimer > 0)
            continue;
        (isBillboard(animal.type) || animal.type == AnimalType::Pillager
            ? hostileCount : passiveCount)++;
    }
    spawnAttemptsLastTick_ = 0;
    spawnSuccessesLastTick_ = 0;
    int passiveSpawned = 0;
    const bool night = daylight <= 0.01f;
    const int candidates = NaturalSpawnCandidates +
        (night ? NightHostileBonusCandidates : 0);
    for (int attempt = 0; attempt < candidates; ++attempt) {
        ++spawnAttemptsLastTick_;
        const float angle = unit(random) * 6.2831853f;
        const float radius = std::sqrt(24.0f * 24.0f +
            unit(random) * (maximumDistance * maximumDistance - 24.0f * 24.0f));
        const int x = static_cast<int>(std::floor(playerPosition.x + std::cos(angle) * radius));
        const int z = static_cast<int>(std::floor(playerPosition.z + std::sin(angle) * radius));
        if (!world.simulationActiveAt(static_cast<float>(x), static_cast<float>(z)))
            continue;
        const bool hostile = unit(random) < HostileCandidateChance;
        if (attempt >= NaturalSpawnCandidates && !hostile)
            continue; // Bonus candidates never replace passive spawns.
        if (hostile ? hostileCount >= HostileMobCap
                    : passiveCount >= PassiveMobCap || passiveSpawnCooldown_ > 0.0f ||
                      passiveSpawned >= 3)
            continue;
        const int terrainY = world.terrainHeight(x, z);
        int feetY = hostile ? std::min(terrainY+1,int(std::floor(playerPosition.y))+24) : terrainY + 1;
        if (feetY < world.minimumY() + 3 || feetY >= world.maximumY() - 2)
            continue;
        // Check the terrain surface and a few blocks below it without scanning the column.
        bool valid = false;
        Block ground = Block::Air;
        for (int probe = 0; probe < (hostile?64:4); ++probe) {
            const int candidateY = feetY - probe;
            if(candidateY<world.minimumY()+2) break;
            if(hostile && std::max(float(world.blockLightAt(x,candidateY+1,z)),float(world.sunlightAt(x,candidateY+1,z))*daylight)>6.f) continue;
            ground = world.getBlock(x, candidateY - 1, z);
            const BlockGeometryProperties shape = blockGeometry(ground);
            if (!isSolid(ground) || blockDefinition(ground).transparent ||
                shape.shape != BlockShape::Cube || ground == Block::Cactus)
                continue;
            const Block feet = world.getBlock(x, candidateY, z);
            const Block head = world.getBlock(x, candidateY + 1, z);
            if (isSolid(feet) || isWater(feet) || isLava(feet) || isSolid(head) || isWater(head) || isLava(head))
                continue;
            feetY = candidateY;
            valid = true;
            break;
        }
        if (!valid)
            continue;
        if (hostile && !world.biomeClimateAt(x,z,float(feetY)).naturalHostiles) continue;
        if (hostile && billboardTouchesSolid(
                world, {x + .5f, feetY + .01f, z + .5f}))
            continue;
        if (!hostile) {
            if (ground != Block::Grass || feetY <= world.seaLevel() ||
                world.biomeNameAt(x, z) == "DESERT")
                continue;
            const std::int64_t key = chunkKey(
                static_cast<int>(std::floor(static_cast<float>(x) / CHUNK_SIZE)),
                static_cast<int>(std::floor(static_cast<float>(z) / CHUNK_SIZE)));
            if (spawnedChunks_.find(key) != spawnedChunks_.end())
                continue;
            spawnedChunks_.insert(key);
            ++passiveSpawned;
        } else {
            const float blockLight = static_cast<float>(world.blockLightAt(x, feetY + 1, z));
            const float skyLight = static_cast<float>(world.sunlightAt(x, feetY + 1, z));
            if (std::max(blockLight, skyLight * daylight) > 6.0f)
                continue;
        }
        Animal animal;
        animal.position = {x + .5f, feetY + .01f, z + .5f};
        animal.type = hostile ? billboardType(billboardChoice(random))
                      : static_cast<AnimalType>(static_cast<int>(unit(random) * 3.0f));
        // Use a position hash, not another RNG draw: the hostile spawn stream
        // and all four billboard selection weights remain exactly unchanged.
        if(!hostile && (std::uint32_t(x)*73856093u ^ std::uint32_t(z)*19349663u)%4==0)animal.type=AnimalType::Chicken;
        if(animal.type==AnimalType::Chicken)animal.resourceTimer=300.f+float((std::uint32_t(x)^std::uint32_t(z))%300);
        animal.health = isBillboard(animal.type)
                        ? billboardMobDefinitions()[billboardIndex(animal.type)].health
                        : animal.type == AnimalType::Cow ? 10.0f : animal.type==AnimalType::Chicken ? 4.f : 8.0f;
        animal.thinkTimer = unit(random) * 2.0f;
        animals_.push_back(animal);
        ++spawnSuccessesLastTick_;
        (hostile ? hostileCount : passiveCount)++;
    }
    if (passiveSpawned > 0)
        passiveSpawnCooldown_ = PassiveSpawnCooldown;
}
MobTarget SurvivalWorld::targetedAnimal(const glm::vec3& origin, const glm::vec3& direction, float reach) const {
    MobTarget best;
    const float lengthSquared = glm::dot(direction, direction);
    if (lengthSquared < 1e-12f || !std::isfinite(lengthSquared) || reach < 0 || !std::isfinite(reach)) return best;
    const glm::vec3 ray = direction / std::sqrt(lengthSquared);
    for (int i = 0; i < static_cast<int>(animals_.size()); ++i) {
        const Animal& a = animals_[i];
        if (a.deathTimer != 0 || a.health <= 0) continue;
        // Reject distant candidates before computing shape poses. Two blocks
        // cover every supported center offset and radius, including livestock.
        const glm::vec3 offset = a.position - origin;
        const float limit = (best.valid() ? best.distance : reach) + 2.f;
        if (glm::dot(offset, offset) > limit * limit) continue;

        float distance;
        glm::vec3 center;
        bool hit;
        if (a.type == AnimalType::Pig || a.type == AnimalType::Cow ||
            a.type == AnimalType::Villager || a.type == AnimalType::Pillager || isBillboard(a.type)) {
            const RenderCuboid bounds = mobOutline(i);
            center = bounds.center;
            hit = rayBox(origin, ray, center - bounds.size * .5f, center + bounds.size * .5f, reach, distance);
        } else {
            center = a.position + glm::vec3(0, .55f, 0);
            hit = raySphere(origin, ray, center, reach, a.age < 0 ? .38f : .68f, distance);
        }
        if (hit && (!best.valid() || distance < best.distance)) best = {i, distance, center};
    }
    return best;
}
MobTarget SurvivalWorld::raycastMobBeforeBlock(const glm::vec3& origin, const glm::vec3& direction,
                                              float reach, float blockDistance) const {
    const MobTarget hit = targetedAnimal(origin, direction, std::min(reach, blockDistance));
    return hit.valid() && hit.distance < blockDistance ? hit : MobTarget{};
}

MobTarget SurvivalWorld::raycastMob(const glm::vec3& o,
                                    const glm::vec3& d,
                                    float reach,
                                    const World& w,
                                    float blockDistance) const {
    const MobTarget result = targetedAnimal(o, d, std::min(reach, blockDistance));
    RayHit obstruction;
    if (result.valid() && w.raycast(o, d, result.distance, obstruction)) return {};
    return result;
}
AttackResult
SurvivalWorld::attackMob(int index, Item held, bool critical, const glm::vec3& attacker,World* recoveryWorld) {
    AttackResult r;
    if (index < 0 || index >= static_cast<int>(animals_.size()))
        return r;
    Animal& a = animals_[index];
    if (a.deathTimer != 0 || a.health <= 0 || a.hurtCooldown > 0)
        return r;
    if(a.type==AnimalType::Villager&&recoveryWorld&&!a.villagerId&&recoveryWorld->hasLoadedChunkAt(int(std::floor(a.position.x)),int(std::floor(a.position.z))))a.villagerId=recoveryWorld->villages.bind(*recoveryWorld,a.home);
    r.hit = true;
    r.critical = critical;
    r.damage = attackDamage(held) * (critical ? 1.5f : 1.f);
    r.position = a.position + glm::vec3(0, isBillboard(a.type) ? BillboardMobHeight * .5f :
        a.type == AnimalType::Pillager ? HumanoidMobHeight * .5f : .55f, 0);
    a.health -= r.damage;
    a.hurtCooldown = .34f;
    a.hurtFlash = .22f;
    glm::vec3 push = a.position - attacker;
    push.y = 0;
    if (glm::dot(push, push) < .001f)
        push = {1, 0, 0};
    else
        push = glm::normalize(push);
    a.velocity += push * (critical ? 6.f : 4.4f);
    a.velocity.y = critical ? 4.2f : 3.f;
    if (isBillboard(a.type) || a.type == AnimalType::Pillager) {
        a.angerTimer = 18.0f;
        a.rememberedTarget = attacker;
        a.memoryTimer = 6.0f;
        if (a.type == AnimalType::Pillager && a.attackWindup > 0 && itemDefinition(held).tool == ToolKind::Axe) {
            a.attackWindup = 0;
            a.attackCooldown = std::max(a.attackCooldown, .8f);
        }
    } else {
        a.fleeTimer = 4.0f;
        a.rememberedTarget = attacker;
    }
    a.thinkTimer = 0.0f;
    if (sounds_) {
        const MobSoundType type = mobSoundType(static_cast<std::uint8_t>(a.type));
        if (a.health <= 0.0f) sounds_->playMobDeath(type, a.position);
        else sounds_->playMobHurt(type, a.position);
    }
    if(a.type==AnimalType::Villager&&recoveryWorld)recoveryWorld->villages.attacked(a.villagerId,false);
    if (a.health <= 0) {
        if(!releaseDrops(a,recoveryWorld)){a.health=1;return r;}
        a.deathTimer = .65f;
        r.killed = true;
        if(recoveryWorld){if(a.type==AnimalType::Villager)recoveryWorld->villages.attacked(a.villagerId,true);else if(isBillboard(a.type)||a.type==AnimalType::Pillager)recoveryWorld->villages.assistance(a.position);}
        spawnExperience(a.position, 4);
    }
    return r;
}
bool SurvivalWorld::releaseDrops(Animal& a,World* world) {
    if(a.dropsReleased)return true;
    std::vector<ItemStack> output;
    auto add=[&](Item i,int n=1){output.push_back({i,n});};
    if(a.type==AnimalType::Cow){add(Item::RawBeef,1+int(std::abs(a.position.x))%2);add(Item::Leather);}
    else if(a.type==AnimalType::Pig)add(Item::RawPork,1+int(std::abs(a.position.z))%2);
    else if(a.type==AnimalType::Chicken&&a.age>=0){add(a.burning.remaining>0?Item::CookedChicken:Item::RawChicken);add(Item::Feather);}
    else if(a.type==AnimalType::Sheep){if(!a.sheared)add(Item::Wool);add(Item::RawMutton,1+int(std::abs(a.position.x))%2);}
    if(drops_.size()+output.size()<=SaveValidation::MaxDrops){
        for(auto stack:output)if(!SaveValidation::stack(stack)||!SaveValidation::position(a.position))return false;
        const auto original=drops_.size();
        if(original+output.size()>drops_.capacity())drops_.reserve(std::max(original+output.size(),std::min<std::size_t>(SaveValidation::MaxDrops,std::max<std::size_t>(16,drops_.capacity()*2))));
        for(auto stack:output)if(!spawnDrop(a.position,stack.item,stack.count,stack.durability)){drops_.resize(original);return false;}
    }else if(!world||!world->retainBuildingDrops(a.position,output))return false;
    a.dropsReleased=true;return true;
}
RenderCuboid SurvivalWorld::mobOutline(int i) const {
    if (i < 0 || i >= static_cast<int>(animals_.size()))
        return {};
    const Animal& a = animals_[i];
    if(a.type==AnimalType::Pig||a.type==AnimalType::Cow)return livestockModelBounds(a.position,a.age<0?.55f:1,a.modelYaw,a.type==AnimalType::Cow);
    if (a.type == AnimalType::Villager || a.type == AnimalType::Pillager)
        return {a.position + glm::vec3(0, HumanoidMobHeight * .5f, 0),
                glm::vec3(HumanoidMobHalfWidth * 2, HumanoidMobHeight, HumanoidMobHalfWidth * 2), {1, 1, 1}};
    if (isBillboard(a.type))
        return {a.position + glm::vec3(0, BillboardMobHeight * .5f, 0),
                glm::vec3(BillboardMobHalfWidth * 2, BillboardMobHeight,
                          BillboardMobHalfWidth * 2), {1, 1, 1}};
    float baby = a.age < 0 ? .55f : 1;
    return {
        a.position + glm::vec3(0, .53f * baby, 0), glm::vec3(1.08f, .95f, .66f) * baby, {1, 1, 1}};
}
bool SurvivalWorld::feedAnimal(const glm::vec3& o, const glm::vec3& d, Item food, const World* world) {
    const MobTarget target = targetedAnimal(o, d, 5);
    const int i = target.index;
    if (!target.valid())
        return false;
    Animal& a = animals_[i];
    const bool ok=(a.type==AnimalType::Cow || a.type==AnimalType::Sheep)?food==Item::Wheat:
        a.type==AnimalType::Pig?(food==Item::Carrot || food==Item::Potato || food==Item::Beetroot):
        a.type==AnimalType::Chicken?(food==Item::Seeds || food==Item::BeetrootSeeds || food==Item::PumpkinSeeds || food==Item::MelonSeeds):false;
    if(!ok || a.health<=0 || a.breedingCooldown>0 || a.age<0 || a.loveTimer>0 || a.deathTimer!=0)return false;
    int nearby=0;for(const auto& other:animals_)if(other.deathTimer==0 && !isBillboard(other.type) && glm::distance(other.position,a.position)<16)++nearby;
    if(nearby>=64 || animals_.size()>=SaveValidation::MaxMobs)return false;
    a.loveTimer=30;a.persistent=true;
    if(a.type==AnimalType::Sheep && a.sheared){a.woolTimer=std::min(a.woolTimer,30.f);}
    for (int j = 0; j < static_cast<int>(animals_.size()); ++j)
        if (j != i && animals_[j].type == a.type && animals_[j].loveTimer > 0 &&
            animals_[j].health>0 && animals_[j].deathTimer==0 && animals_[j].breedingCooldown <= 0 && animals_[j].age >= 0 &&
            glm::distance(animals_[j].position, a.position) < 5) {
            Animal baby = a;
            baby.position = a.position;
            if(world && world->aabbIntersectsSolid(baby.position-glm::vec3(.2f,0,.2f),baby.position+glm::vec3(.2f,.65f,.2f)))continue;
            baby.age = -1200;baby.sheared=false;baby.resourceTimer=450;baby.woolTimer=0;
            baby.loveTimer = 0;
            baby.breedingCooldown = 0;
            baby.health = a.type == AnimalType::Cow ? 10.f : a.type==AnimalType::Chicken ? 4.f : 8.f;
            baby.persistent = true;
            animals_[j].loveTimer = 0;
            animals_[j].breedingCooldown = 300;animals_[j].persistent=true;
            a.loveTimer = 0;
            a.breedingCooldown = 300;
            animals_.push_back(baby);
            spawnExperience(baby.position, 3);
            break;
        }
    return true;
}

bool SurvivalWorld::tendAnimal(int index,Inventory& inventory,bool offhand,bool creative) {
    if(index<0 || index>=int(animals_.size()))return false;
    auto& a=animals_[index];if(a.age<0 || a.deathTimer!=0)return false;
    const auto held=offhand?inventory.equipment(4):inventory.selectedStack();
    if(a.type==AnimalType::Sheep && held.item==Item::Shears && !a.sheared) {
        Inventory candidate=inventory;
        if(!creative && !(offhand?candidate.damageOffhandTool():candidate.damageSelectedTool()))return false;
        if(!spawnDrop(a.position+glm::vec3(0,.6f,0),Item::Wool,2))return false;
        inventory=std::move(candidate);
        a.sheared=true;a.woolTimer=180;a.persistent=true;
        if(sounds_)sounds_->playBlockBreak(Block::Leaves,a.position);
        return true;
    }
    if(a.type==AnimalType::Cow && held.item==Item::Bucket && a.resourceTimer<=0) {
        Inventory candidate=inventory;
        if(!creative && held.count==1) {
            if(!candidate.replaceHeld(offhand,held,{Item::MilkBucket,1}))return false;
        } else {
            if(!creative && !(offhand?candidate.consumeOffhand():candidate.consumeSelected()))return false;
            if(candidate.add(Item::MilkBucket,1)!=0)return false;
        }
        inventory=std::move(candidate);
        a.resourceTimer=60;a.persistent=true;
        if(sounds_)sounds_->playMobAmbient(MobSoundType::Cow,a.position);
        return true;
    }
    return false;
}

bool SurvivalWorld::canSeePlayer(const Animal& animal, const World& world,
                                  const Player& player, float maximumDistance) const {
    const glm::vec3 from = animal.position + glm::vec3(0.0f, 0.8f, 0.0f);
    const glm::vec3 to = player.position() + glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::vec3 delta = to - from;
    const float distance = glm::length(delta);
    if (distance > maximumDistance || distance < 0.001f)
        return false;
    const glm::vec3 step = delta / distance * 0.28f;
    glm::vec3 point = from;
    for (float traveled = 0.28f; traveled < distance - 0.25f; traveled += 0.28f) {
        point += step;
        const Block block = world.getBlock(static_cast<int>(std::floor(point.x)),
                                           static_cast<int>(std::floor(point.y)),
                                           static_cast<int>(std::floor(point.z)));
        if (isSolid(block) && !isDoorOpen(block) && !isLeaf(block) && block != Block::Glass &&
            block != Block::Ice)
            return false;
    }
    return true;
}

void SurvivalWorld::detonate(const glm::vec3& center, World& world, Player& player) {
    const Explosion blast{center, 3.0f, 3.0f, 12.0f, true};
    const glm::vec3 playerCenter = player.position() + glm::vec3(0, .9f, 0);
    const glm::vec3 delta = playerCenter - center;
    const float distance = glm::length(delta);
    if (!player.isCreative() && !player.isSpectator() && distance < blast.radius) {
        const float exposure = explosionExposure(world, center, playerCenter);
        const float damage = explosionDamage(blast, distance, exposure);
        if (damage > 0.0f) {
            const bool blocked=player.damagePhysical(damage,PlayerDamageSource::Explosion,center);
            if(!blocked) player.applyImpulse(glm::normalize(delta + glm::vec3(0, .25f, 0)) *
                                std::min(8.0f, damage * .8f));
        }
    }
    for (Animal& other : animals_) {
        if (other.deathTimer != 0.0f) continue;
        const glm::vec3 target = other.position + glm::vec3(
            0, isBillboard(other.type) ? BillboardMobHeight * .5f : .75f, 0);
        const float separation = glm::length(target - center);
        if (separation >= blast.radius || separation < .01f) continue;
        const float damage = explosionDamage(
            blast, separation, explosionExposure(world, center, target));
        if (damage <= 0.0f) continue;
        other.health -= damage;
        other.velocity += glm::normalize(target - center) * std::min(6.0f, damage);
        other.hurtFlash = .22f;
        if (other.health <= 0.0f) {
            if(!releaseDrops(other,&world)){other.health=1;continue;}
            other.deathTimer = .65f;
            if (sounds_)
                sounds_->playMobDeath(mobSoundType(static_cast<std::uint8_t>(other.type)),
                                      other.position);
        }
    }
    int releasedDrops = 0;
    damageExplosionTerrain(world, blast, [&](const glm::ivec3& cell, Block) {
        world.takeBlockEntityContents(cell);
    },[&](const glm::ivec3& cell,Block block){
        const glm::vec3 dropPosition = glm::vec3(cell) + glm::vec3(.5f);
        auto output=world.blockEntityContents(cell);
        const Item item = blockDefinition(block).drop;
        const bool resource=item!=Item::None&&!isDoorUpper(block)&&releasedDrops<64;
        if(resource)output.push_back({item,1,isDurable(item)?Inventory::maxDurability(item):0});
        if(!world.retainBuildingDrops(dropPosition,output))return false;
        if(resource)++releasedDrops;return true;
    });
    world.flushBuildingDrops(*this);
    explosionEffects_.push_back(center);
}

void SurvivalWorld::updateArrows(float dt, World& world, Player& player) {
    for (Arrow& arrow : arrows_) {
        if (!arrow.active) continue;
        arrow.age += dt;
        if (arrow.age > 8.0f || !world.simulationActiveAt(arrow.position.x, arrow.position.z) ||
            glm::distance(arrow.position, player.position()) > 110.0f) {
            arrow.active = false;
            continue;
        }
        const int steps = std::max(1, static_cast<int>(std::ceil(dt / .025f)));
        const float step = dt / steps;
        for (int index = 0; index < steps && arrow.active; ++index) {
            const glm::vec3 movement = arrow.velocity * step;
            const float length = glm::length(movement);
            RayHit obstacle;
            const bool blockHit = length > .0001f &&
                world.raycast(arrow.position, movement / length, length, obstacle);
            float playerHitDistance = 0.0f;
            const bool playerHit = !player.isCreative() && !player.isSpectator() &&
                !player.isDead() && length > .0001f &&
                rayBox(arrow.position, movement / length, player.aabbMinimum(),
                       player.aabbMaximum(), length, playerHitDistance);
            if (blockHit && (!playerHit || obstacle.distance <= playerHitDistance)) {
                arrow.active = false;
                break;
            }
            if (playerHit) {
                const bool blocked=player.damagePhysical(3.0f, PlayerDamageSource::Projectile,arrow.position);
                if(!blocked) player.applyImpulse(glm::normalize(movement) * 1.8f);
                arrow.active = false;
                break;
            }
            arrow.position += movement;
            arrow.velocity.y -= 8.0f * step;
        }
    }
    arrows_.erase(std::remove_if(arrows_.begin(), arrows_.end(),
        [](const Arrow& arrow) { return !arrow.active; }), arrows_.end());
}

void SurvivalWorld::burningPositions(std::vector<glm::vec3>& p) const {p.clear();for(const auto& a:animals_) if(a.deathTimer==0 && a.burning.remaining>0) p.push_back(a.position+glm::vec3(0,.6f,0));}

std::vector<glm::vec3> SurvivalWorld::takeExplosionEffects() {
    std::vector<glm::vec3> result;
    result.swap(explosionEffects_);
    return result;
}

bool SurvivalWorld::canNavigateTo(const Animal& animal, const World& world,
                                   const glm::vec2& direction) const {
    if (glm::dot(direction, direction) < 0.001f)
        return true;
    if(animal.type==AnimalType::Villager){float surface=0;return villageFooting(world,{animal.position.x+direction.x*.35f,animal.position.z+direction.y*.35f},animal.position.y,-1.05f,1.02f,surface)||villageFooting(world,{animal.position.x+direction.x*.95f,animal.position.z+direction.y*.95f},animal.position.y,-1.05f,1.02f,surface);}
    const glm::vec2 target(animal.position.x + direction.x * 1.2f,
                           animal.position.z + direction.y * 1.2f);
    const int x = static_cast<int>(std::floor(target.x));
    const int z = static_cast<int>(std::floor(target.y));
    const int currentFeet = static_cast<int>(std::floor(animal.position.y + 0.05f));
    const bool billboard = isBillboard(animal.type);
    if (billboard) {
        float surface = 0.0f;
        return billboardFooting(world, target, animal.position.y, -1.05f, 1.02f, surface);
    }
    for (int rise : {0, 1, -1}) {
        const int feetY = currentFeet + rise;
        const Block ground = world.getBlock(x, feetY - 1, z);
        const BlockGeometryProperties shape = blockGeometry(ground);
        if (!isSolid(ground) || shape.shape != BlockShape::Cube ||
            blockDefinition(ground).transparent || ground == Block::Cactus)
            continue;
        const Block feet = world.getBlock(x, feetY, z);
        const Block head = world.getBlock(x, feetY + 1, z);
        if ((!isSolid(feet) || isDoorOpen(feet)) && !isWater(feet) &&
            feet != Block::Cactus &&
            (!isSolid(head) || isDoorOpen(head)) && !isWater(head) &&
            head != Block::Cactus)
            return true;
    }
    return false;
}

glm::vec2 SurvivalWorld::chooseNavigationHeading(Animal& animal, World& world,
                                                  const glm::vec2& desired) {
    ++navigationQueriesLastTick_;
    if (glm::dot(desired, desired) < 0.001f)
        return {0.0f, 0.0f};
    const glm::vec2 forward = glm::normalize(desired);
    constexpr std::array<float, 8> turns{0.0f, 0.60f, -0.60f, 1.18f,
                                          -1.18f, 1.75f, -1.75f, 3.14159f};
    float bestScore = -100.0f;
    glm::vec2 best(0.0f);
    for (float turn : turns) {
        const float cosine = std::cos(turn);
        const float sine = std::sin(turn);
        const glm::vec2 candidate(forward.x * cosine - forward.y * sine,
                                   forward.x * sine + forward.y * cosine);
        if (!canNavigateTo(animal, world, candidate))
            continue;
        const float score = glm::dot(candidate, forward) +
                            glm::dot(candidate, animal.heading) * 0.14f;
        if (score > bestScore) {
            bestScore = score;
            best = candidate;
        }
    }
    return best;
}
void SurvivalWorld::updateAnimal(Animal& a, float dt, World& w, Player& player,
                                 const Inventory& inventory, float daylight) {
    (void)daylight;
    a.attackCooldown = std::max(0.f, a.attackCooldown - dt);
    a.hurtCooldown = std::max(0.f, a.hurtCooldown - dt);
    a.hurtFlash = std::max(0.f, a.hurtFlash - dt);
    a.loveTimer = std::max(0.f, a.loveTimer - dt);
    a.breedingCooldown = std::max(0.f, a.breedingCooldown - dt);
    a.age = std::min(0.f, a.age + dt);
    if(a.type==AnimalType::Villager&&talkingVillager&&talkingVillager==a.villagerId&&a.fleeTimer<=0){a.heading={0,0};a.thinkTimer=0;}
    if (a.deathTimer > 0) {
        a.deathTimer -= dt;
        a.position.y -= dt * .35f;
        if (a.deathTimer <= 0)
            a.deathTimer = -.001f;
        return;
    }
    if(a.type==AnimalType::Cow || a.type==AnimalType::Sheep || a.type==AnimalType::Chicken) {
        a.resourceTimer=std::max(0.f,a.resourceTimer-dt);
        if(a.type==AnimalType::Sheep && a.sheared) {
            a.woolTimer=std::max(0.f,a.woolTimer-dt);
            if(a.woolTimer<=0 && w.getBlock(int(std::floor(a.position.x)),int(std::floor(a.position.y-.1f)),int(std::floor(a.position.z)))==Block::Grass)a.sheared=false;
        }
        if(a.type==AnimalType::Chicken && a.age>=0 && a.resourceTimer<=0) {
            if(spawnDrop(a.position+glm::vec3(0,.2f,0),Item::Egg))a.resourceTimer=300.f+float((std::uint32_t(std::abs(a.position.x)*13)^std::uint32_t(std::abs(a.position.z)*31))%300);
        }
        if(a.type==AnimalType::Chicken)a.gait=std::fmod(a.gait+dt*12.f,6.2831853f);
    }
    a.thinkTimer -= dt;
    a.fleeTimer = std::max(0.0f, a.fleeTimer - dt);
    a.angerTimer = std::max(0.0f, a.angerTimer - dt);
    a.memoryTimer = std::max(0.0f, a.memoryTimer - dt);
    a.idleTimer = std::max(0.0f, a.idleTimer - dt);
    a.lungeCooldown = std::max(0.0f, a.lungeCooldown - dt);
    a.stepJumpCooldown = std::max(0.0f, a.stepJumpCooldown - dt);
    const glm::vec3 delta = player.position() - a.position;
    const float distance = glm::length(delta);
    const bool pillager = a.type == AnimalType::Pillager;
    const BillboardMobDefinition* definition = isBillboard(a.type)
        ? &billboardMobDefinitions()[billboardIndex(a.type)] : nullptr;
    const bool silentExploder = definition &&
        definition->behavior == BillboardBehavior::ExplosiveChase;
    if (sounds_ && distance < 25.0f && !silentExploder) {
        if (a.ambientSoundTimer == 3.0f) {
            a.ambientSoundTimer +=
                std::abs(std::sin(a.position.x * 7.13f + a.position.z * 13.61f)) * 7.0f;
        }
        a.ambientSoundTimer -= dt;
        if (a.ambientSoundTimer <= 0.0f) {
            sounds_->playMobAmbient(mobSoundType(static_cast<std::uint8_t>(a.type)), a.position);
            a.ambientSoundTimer = 5.0f +
                std::abs(std::sin(a.position.x * 5.71f + a.position.z * 3.17f + a.age)) * 8.0f;
        }
        a.stepSoundTimer -= dt;
        if (a.grounded && glm::dot(a.heading, a.heading) > .1f &&
            a.stepSoundTimer <= 0.0f) {
            sounds_->playMobStep(mobSoundType(static_cast<std::uint8_t>(a.type)), a.position);
            a.stepSoundTimer = .43f;
        }
    }
    const bool hostile = !player.isCreative() && !player.isSpectator() &&
        (pillager || isBillboard(a.type));
    const Item heldFood = inventory.selectedItem();
    const bool preferredFood = !player.isSpectator() &&
        (a.type == AnimalType::Cow || a.type == AnimalType::Sheep
                                   ? heldFood == Item::Wheat
                               : a.type == AnimalType::Pig ? (heldFood==Item::Carrot || heldFood==Item::Potato || heldFood==Item::Beetroot)
                               : a.type==AnimalType::Chicken ? (heldFood==Item::Seeds || heldFood==Item::BeetrootSeeds || heldFood==Item::PumpkinSeeds || heldFood==Item::MelonSeeds) : false);
    if (pillager) {
        updatePillagerTactics(a, dt, w, player);
    } else if (a.thinkTimer <= 0.0f) {
        const float detectionRange = definition ? definition->detectionRange :
                                     hostile ? 14.0f : 8.0f;
        const bool visible = distance < detectionRange &&
                             canSeePlayer(a, w, player, detectionRange);
        glm::vec2 desired(0.0f);
        bool active = false;
        if (a.type == AnimalType::Villager) {
            if(!a.villagerId)a.villagerId=w.villages.bind(w,a.home);
            if(auto n=w.villages.npc(a.villagerId))a.home=glm::vec3(n->home)+glm::vec3(.5f,.01f,.5f);
            w.villages.destination(a.villagerId,w.villageTime,false,a.fleeTimer>0);
            for (const Animal& nearby : animals_) {
                if ((!isBillboard(nearby.type) &&
                     nearby.type != AnimalType::Pillager) || nearby.deathTimer > 0.0f || nearby.health<=0 || std::abs(nearby.position.y-a.position.y)>4)
                    continue;
                const glm::vec2 threat(nearby.position.x - a.position.x,
                                       nearby.position.z - a.position.z);
                if (glm::dot(threat, threat) < 49.0f) {
                    a.rememberedTarget = nearby.position;
                    a.fleeTimer = std::max(a.fleeTimer, 2.0f);
                    break;
                }
            }
        }
        if (hostile && visible) {
            a.rememberedTarget = player.position();
            a.memoryTimer = definition &&
                definition->behavior == BillboardBehavior::MeleeChase ? 4.0f : 3.0f;
        }
        if (a.fleeTimer > 0.0f) {
            if(a.type==AnimalType::Villager)w.villages.destination(a.villagerId,w.villageTime,false,true);
            desired = glm::vec2(a.position.x - a.rememberedTarget.x,
                                a.position.z - a.rememberedTarget.z);
            active = true;
        } else if (hostile && a.memoryTimer > 0.0f) {
            desired = glm::vec2(a.rememberedTarget.x - a.position.x,
                                a.rememberedTarget.z - a.position.z);
            if (definition && definition->behavior == BillboardBehavior::RangedAttack &&
                visible) {
                if (distance < 5.0f) desired = -desired;
                else if (distance < 12.0f) desired = glm::vec2(0);
            }
            active = true;
        } else if (a.type == AnimalType::Villager && weather_ && weather_->intensity()>.4f &&
                   Weather::precipitation(w,static_cast<int>(std::floor(a.position.x)),static_cast<int>(std::floor(a.position.z)))!=Precipitation::None) {
            w.villages.destination(a.villagerId,w.villageTime,true,false);
            desired=glm::vec2(0); active=false;
            if(Weather::exposed(w,a.position+glm::vec3(0,1.5f,0))) {
                // Search only at the existing think cadence and while exposed.
                glm::vec3 shelter=a.home;
                float best=std::numeric_limits<float>::max();
                for(int z=-6;z<=6;z+=2) for(int x=-6;x<=6;x+=2) {
                    const glm::vec3 p=a.position+glm::vec3(x,0,z);
                    if (!Weather::exposed(w,p+glm::vec3(0,1.5f,0)) &&
                        !w.aabbIntersectsSolid(p-glm::vec3(.3f,0,.3f),p+glm::vec3(.3f,1.8f,.3f))) {
                        const float d=glm::dot(p-a.position,p-a.position);
                        if(d<best) {best=d;shelter=p;}
                    }
                }
                desired={shelter.x-a.position.x,shelter.z-a.position.z}; active=true;
            }
        } else if(a.type==AnimalType::Villager&&a.villagerId){
            const auto target=w.villages.destination(a.villagerId,w.villageTime,false,false);
            desired=glm::vec2(target.x-a.position.x,target.z-a.position.z);active=glm::dot(desired,desired)>1.5f;
            if(active&&talkingVillager!=a.villagerId)desired=villageHeading(a,w,target);
            if(talkingVillager==a.villagerId){desired={0,0};active=false;}
            // A brief glance at a nearby peer during the evening gathering.
            // This bounded search runs on the existing think cadence only.
            if(!active&&w.villageTime>=480&&w.villageTime<700&&talkingVillager!=a.villagerId){
                unsigned examined=0;for(const auto& peer:animals_){if(++examined>32)break;
                    if(&peer==&a||peer.type!=AnimalType::Villager||peer.health<=0||peer.deathTimer>0)continue;
                    if(glm::distance(peer.position,a.position)<4){a.rememberedTarget=peer.position;a.memoryTimer=2;break;}
                }
            }
        } else if (!hostile && preferredFood && visible) {
            desired = glm::vec2(delta.x, delta.z);
            active = true;
        } else if (a.type == AnimalType::Villager &&
                   glm::distance(glm::vec2(a.position.x, a.position.z),
                                 glm::vec2(a.home.x, a.home.z)) > 12.0f) {
            desired = glm::vec2(a.home.x - a.position.x, a.home.z - a.position.z);
            active = true;
        } else if (a.idleTimer <= 0.0f) {
            a.wanderPhase += 1.0f;
            const float phase = std::abs(std::sin(a.position.x * 11.7f +
                a.position.z * 7.3f + a.wanderPhase * 2.17f));
            if (phase < 0.24f) {
                a.idleTimer = 1.5f + phase * 4.0f;
            } else {
                const float angle = phase * 31.4f;
                desired = {std::cos(angle), std::sin(angle)};
                active = true;
            }
        }
        if (active && glm::dot(desired, desired) > 0.01f)
            a.heading = chooseNavigationHeading(a, w, desired);
        else
            a.heading = {0.0f, 0.0f};
        if (definition && definition->behavior == BillboardBehavior::WallClimbLunge &&
            hostile && a.memoryTimer > 0.0f &&
            glm::dot(a.heading, a.heading) < .01f &&
            glm::dot(desired, desired) > .01f) {
            const glm::vec2 direction = glm::normalize(desired);
            const glm::vec3 ahead = a.position +
                glm::vec3(direction.x * .45f, 0, direction.y * .45f);
            const bool supported = w.isSolidAt(
                static_cast<int>(std::floor(a.position.x)),
                static_cast<int>(std::floor(a.position.y - .1f)),
                static_cast<int>(std::floor(a.position.z)));
            if (supported && billboardTerrainLoaded(w, {ahead.x, ahead.z}) &&
                billboardTouchesSolid(w, ahead))
                a.heading = direction;
        }
        a.thinkTimer = hostile && a.memoryTimer > 0.0f ? 0.28f
                     : active ? 0.65f : 1.8f;
        if(a.type==AnimalType::Villager)a.thinkTimer+=float(a.villagerId%17)*.017f;
    }
    if (hostile && silentExploder) {
        if (distance < 3.0f && canSeePlayer(a, w, player, 4.0f))
            a.fuseTimer += dt;
        else
            a.fuseTimer = std::max(0.0f, a.fuseTimer - dt * 2.0f);
        if (a.fuseTimer > 0.0f)
            a.hurtFlash = std::max(a.hurtFlash, .08f + .12f * a.fuseTimer / 1.5f);
        if (a.fuseTimer >= 1.5f) {
            a.deathTimer = -.001f;
            detonate(a.position + glm::vec3(0, BillboardMobHeight * .5f, 0), w, player);
            return;
        }
    }
    if (hostile && definition && definition->behavior == BillboardBehavior::RangedAttack &&
        distance < definition->detectionRange && a.attackCooldown <= 0.0f &&
        canSeePlayer(a, w, player, definition->detectionRange) && arrows_.size() < 64) {
        const glm::vec3 origin = a.position + glm::vec3(0, BillboardMobHeight * .75f, 0);
        const float travel = distance / 17.0f;
        glm::vec3 aim = player.position() + glm::vec3(0, 1.05f, 0) +
                        player.velocity() * std::min(.35f, travel * .35f);
        aim.y += 4.0f * travel * travel;
        const float spread = .02f + distance * .004f;
        a.wanderPhase += 1.0f;
        aim.x += std::sin(a.position.x * 7.1f + a.wanderPhase * 3.7f) * spread;
        aim.z += std::cos(a.position.z * 9.3f + a.wanderPhase * 2.1f) * spread;
        arrows_.push_back({origin, glm::normalize(aim - origin) * 17.0f,
                           0.0f, true, static_cast<std::uint8_t>(a.type)});
        a.attackCooldown = 2.4f;
    }
    if (hostile && definition && definition->behavior == BillboardBehavior::WallClimbLunge &&
        a.grounded && a.lungeCooldown <= 0.0f && distance >= 2.5f && distance <= 5.0f &&
        canSeePlayer(a, w, player, 5.5f)) {
        glm::vec2 toward(delta.x, delta.z);
        if (glm::dot(toward, toward) > .01f) {
            toward = glm::normalize(toward);
            a.velocity.x += toward.x * 5.0f;
            a.velocity.z += toward.y * 5.0f;
            a.velocity.y = 6.0f;
            a.grounded = false;
            a.lungeCooldown = 2.2f;
        }
    }
    if (hostile && definition && distance < 1.5f && a.attackCooldown <= 0.0f &&
        definition->behavior != BillboardBehavior::ExplosiveChase &&
        definition->behavior != BillboardBehavior::RangedAttack &&
        canSeePlayer(a, w, player)) {
        const float previousHealth = player.health();
        player.damagePhysical(definition->damage, PlayerDamageSource::Melee,a.position+glm::vec3(0,1,0));
        if (player.health() < previousHealth && distance > .01f)
            player.applyImpulse(glm::normalize(delta + glm::vec3(0, .15f, 0)) * 1.6f);
        a.attackCooldown = definition->attackCooldown;
    }
    const float speed = a.fleeTimer > 0.0f ? 2.65f
                        : hostile && a.memoryTimer > 0.0f
                            ? (isBillboard(a.type)
                                   ? billboardMobDefinitions()[billboardIndex(a.type)].chaseSpeed
                                   : 2.35f)
                        : isBillboard(a.type)
                            ? billboardMobDefinitions()[billboardIndex(a.type)].wanderSpeed
                        : preferredFood && distance < 8.0f ? 1.15f : 0.75f;
    const float movementScale = a.fuseTimer > 0.0f ? .12f : 1.0f;
    glm::vec3 move(a.heading.x * speed * movementScale + a.velocity.x, 0,
                   a.heading.y * speed * movementScale + a.velocity.z);
    glm::vec3 next = a.position + move * dt;
    const bool billboard = isBillboard(a.type);
    int fy = static_cast<int>(std::floor(a.position.y + .05f));
    const glm::vec3 wallProbe = a.position + glm::vec3(a.heading.x * .45f, 0, a.heading.y * .45f);
    const bool climbingWall = definition &&
        definition->behavior == BillboardBehavior::WallClimbLunge && hostile &&
        billboardTerrainLoaded(w, {wallProbe.x, wallProbe.z}) && billboardTouchesSolid(w, wallProbe);
    const bool navigationBlocked = !pillager && a.grounded && glm::dot(a.heading, a.heading) > .01f &&
        !canNavigateTo(a, w, a.heading) && !climbingWall;
    if (navigationBlocked) {
        next.x = a.position.x;
        next.z = a.position.z;
        a.thinkTimer = 0.0f;
    }
    if(!pillager&&!billboard){const auto obstruction=w.getBlock(int(std::floor(next.x)),int(std::floor(a.position.y)),int(std::floor(next.z)));const auto building=buildingDefinition(obstruction);if(building && (building->shape==BuildingShape::Fence || building->shape==BuildingShape::Wall || (building->shape==BuildingShape::FenceGate && !(blockProperties(obstruction)&8)))){next.x=a.position.x;next.z=a.position.z;}}
    int ax = static_cast<int>(std::floor(next.x)), az = static_cast<int>(std::floor(next.z));
    if (!pillager && !billboard && w.isSolidAt(ax, fy, az) &&
        !isDoorOpen(w.getBlock(ax, fy, az))) {
        if ((!w.isSolidAt(ax, fy + 1, az) ||
             isDoorOpen(w.getBlock(ax, fy + 1, az))) &&
            (!w.isSolidAt(ax, fy + 2, az) ||
             isDoorOpen(w.getBlock(ax, fy + 2, az))))
            next.y += 1;
        else {
            if (!(definition && definition->behavior == BillboardBehavior::WallClimbLunge &&
                  hostile)) {
                next.x = a.position.x;
                next.z = a.position.z;
            }
            a.thinkTimer = 0.0f;
        }
    }
    a.velocity.x *= std::pow(.08f, dt);
    a.velocity.z *= std::pow(.08f, dt);
    if (billboard && hostile && a.grounded && a.stepJumpCooldown <= 0.0f &&
        a.memoryTimer > 0.0f && glm::dot(a.heading, a.heading) > .01f &&
        billboardTouchesSolid(w, glm::vec3(next.x, a.position.y, next.z))) {
        const glm::vec2 probe(a.position.x + a.heading.x * .95f,
                              a.position.z + a.heading.y * .95f);
        float stepSurface = 0.0f;
        if (billboardFooting(w, probe, a.position.y, .08f, 1.02f, stepSurface) &&
            !billboardTouchesSolid(w, a.position + glm::vec3(0, .25f, 0)) &&
            !billboardTouchesSolid(w, a.position +
                                   glm::vec3(0, stepSurface - a.position.y + .02f, 0))) {
            a.velocity.y = std::max(a.velocity.y, 6.8f);
            a.grounded = false;
            a.stepJumpCooldown = .7f;
        }
    }
    if(pillager)movePillager(a,w,move,dt,next);
    else if(a.type==AnimalType::Villager)moveVillager(a,w,navigationBlocked?glm::vec3(0):move,dt,next);
    else if(a.type==AnimalType::Pig||a.type==AnimalType::Cow)next=moveLivestock(w,a.position,navigationBlocked?glm::vec3(0):move,dt,a.type==AnimalType::Cow,a.velocity,a.grounded);
    else if (billboard) {
        next = a.position;
        glm::vec3 allowedMove = move;
        if (navigationBlocked) {
            allowedMove.x = 0;
            allowedMove.z = 0;
            a.thinkTimer = 0;
        }
        const bool climb = definition &&
            definition->behavior == BillboardBehavior::WallClimbLunge && hostile &&
            a.memoryTimer > 0 && glm::dot(a.heading, a.heading) > .01f;
        moveBillboard(w, next, a.velocity, allowedMove, dt, climb, a.grounded);
        if (std::abs(next.x - a.position.x) < .0001f &&
            std::abs(next.z - a.position.z) < .0001f && glm::dot(move, move) > .01f)
            a.thinkTimer = 0;
    } else {
        a.velocity.y -= 18 * dt;
        next.y += a.velocity.y * dt;
        const int bx = static_cast<int>(std::floor(next.x));
        const int bz = static_cast<int>(std::floor(next.z));
        const int below = static_cast<int>(std::floor(next.y - .08f));
        if (w.isSolidAt(bx, below, bz) && !isDoorOpen(w.getBlock(bx, below, bz))) {
            next.y = below + 1.01f;
            a.velocity.y = 0;
            a.grounded = true;
        } else {
            a.grounded = false;
        }
    }
    if(a.type==AnimalType::Villager&&a.grounded&&((navigationBlocked)||(glm::length(glm::vec2(next.x-a.position.x,next.z-a.position.z))<.0001f&&glm::dot(move,move)>.01f))){a.heading={0,0};a.thinkTimer=1.5f;}
    if(a.type==AnimalType::Pig||a.type==AnimalType::Cow){
        const auto moved=glm::vec2(next.x-a.position.x,next.z-a.position.z);
        advanceLivestockPose(a.modelYaw,a.gait,a.modelMotion,a.modelClock,moved,a.heading,dt,a.grounded,a.type==AnimalType::Cow);
    }
    if(a.type==AnimalType::Villager){
        const float moved=glm::length(glm::vec2(next.x-a.position.x,next.z-a.position.z));
        a.modelClock=std::fmod(a.modelClock+dt,62.831853f);
        a.gait=std::fmod(a.gait+moved*8.f,6.2831853f);
        a.modelMotion+=(std::min(1.f,moved/std::max(.001f,dt)) - a.modelMotion)*(1-std::exp(-dt*12));
        a.villageTalking=talkingVillager&&talkingVillager==a.villagerId&&a.fleeTimer<=0;
        glm::vec2 facing=a.heading;
        if(a.villageTalking)facing={player.position().x-next.x,player.position().z-next.z};
        else if(a.memoryTimer>0&&glm::dot(facing,facing)<.01f)facing={a.rememberedTarget.x-next.x,a.rememberedTarget.z-next.z};
        if(glm::dot(facing,facing)>.01f){float target=std::atan2(facing.x,facing.y);const float yawDelta=std::remainder(target-a.modelYaw,6.2831853f);a.modelYaw+=yawDelta*(1-std::exp(-dt*10));}
        if(auto n=w.villages.npc(a.villagerId)){a.villageJob=unsigned(n->job);a.villageRoutine=n->routine;auto town=w.villages.village(n->village);auto work=town&&(town->projects&2)&&n->job==VillageJob::Merchant?glm::vec3(town->projectOrigin[1])+glm::vec3(.5f,1.01f,2.5f):glm::vec3(n->work)+glm::vec3(.5f,.01f,.5f);a.villageWorking=n->routine==0&&!a.villageTalking&&moved<.002f&&glm::distance(next,work)<1.5f;}
    }
    a.position = next;
    const bool humanoid = pillager || a.type == AnimalType::Villager;
    const float halfWidth = humanoid ? HumanoidMobHalfWidth : billboard ? BillboardMobHalfWidth : .38f;
    const glm::vec3 mobMinimum = a.position + glm::vec3(-halfWidth, 0.0f, -halfWidth);
    const glm::vec3 mobMaximum = a.position +
        glm::vec3(halfWidth, humanoid ? HumanoidMobHeight : billboard ? BillboardMobHeight : 1.15f, halfWidth);
    const int burnDamage=a.burning.update(dt,w.aabbTouchesBlock(mobMinimum,mobMaximum,Block::Lava),
                                         w.aabbTouchesBlock(mobMinimum,mobMaximum,Block::Water));
    if (burnDamage>0 || (a.hurtCooldown <= 0.0f && w.aabbTouchesBlock(mobMinimum, mobMaximum, Block::Cactus))) {
        a.health -= burnDamage>0?float(burnDamage):1.f;
        a.hurtCooldown = 0.65f;
        a.hurtFlash = 0.22f;
        if (sounds_) {
            const MobSoundType type = mobSoundType(static_cast<std::uint8_t>(a.type));
            if (a.health <= 0.0f) sounds_->playMobDeath(type, a.position);
            else sounds_->playMobHurt(type, a.position);
        }
        if (a.health <= 0.0f) {
            if(!releaseDrops(a,&w)){a.health=1;return;}
            a.deathTimer = 0.65f;
            spawnExperience(a.position, 2);
        }
    }
}
void SurvivalWorld::update(float dt, World& w, Player& p, Inventory& i, float day) {
    if (!p.isSpectator()) {
        lastActivePlayerPosition_ = p.position();
        hasActivePlayerPosition_ = true;
    }
    spawnAccumulator_ += dt;
    passiveSpawnCooldown_ = std::max(0.0f, passiveSpawnCooldown_ - dt);
    if (spawnAccumulator_ >= 5.0f) {
        spawnAccumulator_ = std::fmod(spawnAccumulator_, 5.0f);
        for (const StructureMobMarker& marker :
             w.takeActiveStructureMobMarkers(!p.isSpectator()))
            spawnStructureMob({marker.x, marker.y, marker.z}, marker.hostile);
        if (!p.isSpectator())
            spawnNearbyAnimals(w, p.position(), day);
    }
    villageNavigationBudget_=2;villageNodesLastTick_=villageQueriesLastTick_=0;
    pillagerNavigationBudget_ = 2;
    navigationQueriesLastTick_ = 0;
    const auto aiStart = std::chrono::steady_clock::now();
    const glm::vec3 playerPosition = p.position();
    const glm::vec3 despawnReference = p.isSpectator()
        ? (hasActivePlayerPosition_ ? lastActivePlayerPosition_ : glm::vec3(0.0f))
        : playerPosition;
    auto intervalFor = [&](const glm::vec3& position, float nearDistance) {
        const glm::vec2 delta(position.x - playerPosition.x, position.z - playerPosition.z);
        const float distanceSquared = glm::dot(delta, delta);
        if (distanceSquared < nearDistance * nearDistance)
            return 0.0f;
        return distanceSquared < 80.0f * 80.0f ? 0.10f : 0.20f;
    };
    for (auto& a : animals_) {
        const bool active = w.simulationActiveAt(a.position.x, a.position.z);
        const bool pillager = a.type == AnimalType::Pillager;
        if (pillager && (!active || !w.hasLoadedChunkAt(int(std::floor(a.position.x)), int(std::floor(a.position.z))))) {
            a.attackWindup = a.detourTimer = a.memoryTimer = a.simulationAccumulator = 0;
            a.heading = {};
            a.thinkTimer = 0;
            continue;
        }
        if (!active)
            continue;
        if(a.type==AnimalType::Villager&&!w.hasLoadedChunkAt(int(std::floor(a.position.x)),int(std::floor(a.position.z))))continue;
        if(a.type==AnimalType::Villager&&a.health>0&&a.deathTimer<=0&&!a.villagerId)a.villagerId=w.villages.bind(w,a.home);
        a.simulationAccumulator += dt;
        const float interval = intervalFor(a.position, 24.0f);
        if (a.simulationAccumulator >= interval) {
            updateAnimal(a, a.simulationAccumulator, w, p, i, day);
            if(a.villagerId&&a.health<=0)if(auto n=w.villages.npc(a.villagerId))n->dead=true;
            a.simulationAccumulator = 0.0f;
        }
    }
    updateArrows(dt, w, p);
    aiMilliseconds_ = std::chrono::duration<float, std::milli>(
        std::chrono::steady_clock::now() - aiStart).count();
    // Natural populations stay local even when the simulation radius is large.
    // Persistent (saved or bred) animals are never removed by this rule.
    const float despawnDistance = std::clamp(
        static_cast<float>(w.simulationDistance() * CHUNK_SIZE + 16), 48.0f, 160.0f);
    animals_.erase(std::remove_if(animals_.begin(),
                                  animals_.end(),
                                  [&](const Animal& animal) {
                                      if (animal.deathTimer < 0)
                                          return true;
                                      if (animal.persistent)
                                          return false;
                                      const glm::vec2 delta(animal.position.x - despawnReference.x,
                                                            animal.position.z - despawnReference.z);
                                      const float limit = isBillboard(animal.type) ||
                                                          animal.type == AnimalType::Pillager
                                                              ? despawnDistance
                                                              : despawnDistance + 48.0f;
                                      return glm::dot(delta, delta) > limit * limit;
                                  }),
                   animals_.end());
    for (auto& d : drops_) {
        if (!w.simulationActiveAt(d.position.x, d.position.z))
            continue;
        d.simulationAccumulator += dt;
        const float interval = intervalFor(d.position, 12.0f);
        if (d.simulationAccumulator < interval)
            continue;
        const float step = d.simulationAccumulator;
        d.simulationAccumulator = 0.0f;
        d.age += step;
        d.velocity.y -= 9.8f * step;
        glm::vec3 n = d.position + d.velocity * step;
        if (w.isSolidAt(static_cast<int>(std::floor(n.x)),
                        static_cast<int>(std::floor(n.y)),
                        static_cast<int>(std::floor(n.z))))
            d.velocity = glm::vec3(0);
        else
            d.position = n;
        if (!p.isSpectator() && d.age >= d.pickupDelay &&
            glm::distance(d.position, p.position() + glm::vec3(0, .8f, 0)) < 1.4f) {
            const int before = d.stack.count;
            int left = i.add(d.stack.item, d.stack.count, d.stack.durability,d.stack.identity);
            d.stack.count = left;
            if (sounds_ && left < before) sounds_->playItemPickup();
        }
    }
    drops_.erase(std::remove_if(drops_.begin(),
                                drops_.end(),
                                [](const Drop& d) { return d.age > 180 || d.stack.count <= 0; }),
                 drops_.end());
    for (auto& o : experienceOrbs_) {
        if (!w.simulationActiveAt(o.position.x, o.position.z))
            continue;
        o.simulationAccumulator += dt;
        const float interval = intervalFor(o.position, 12.0f);
        if (o.simulationAccumulator < interval)
            continue;
        const float step = o.simulationAccumulator;
        o.simulationAccumulator = 0.0f;
        o.age += step;
        glm::vec3 target = p.position() + glm::vec3(0, .8f, 0), delta = target - o.position;
        float dist = glm::length(delta);
        if (!p.isSpectator() && dist < 7 && dist > .01f)
            o.velocity += glm::normalize(delta) * (10.f * step);
        o.velocity *= std::pow(.45f, step);
        o.position += o.velocity * step;
        if (!p.isSpectator() && dist < .75f) {
            p.addExperience(o.value);
            if (sounds_ && o.value > 0) sounds_->playXpPickup();
            o.value = 0;
        }
    }
    experienceOrbs_.erase(
        std::remove_if(experienceOrbs_.begin(),
                       experienceOrbs_.end(),
                       [](const ExperienceOrb& o) { return o.age > 120 || o.value <= 0; }),
        experienceOrbs_.end());
}

SurvivalWorld::MobDiagnostics SurvivalWorld::diagnostics(
    const glm::vec3& playerPosition) const {
    (void)playerPosition;
    MobDiagnostics result;
    result.passiveCap = PassiveMobCap;
    result.hostileCap = HostileMobCap;
    result.spawnAttempts = spawnAttemptsLastTick_;
    result.spawnSuccesses = spawnSuccessesLastTick_;
    result.navigationQueries = navigationQueriesLastTick_;
    result.aiMilliseconds = aiMilliseconds_;
    result.arrows = static_cast<int>(arrows_.size());
    for (const Animal& animal : animals_) {
        if (animal.deathTimer > 0)
            continue;
        (isBillboard(animal.type) || animal.type == AnimalType::Pillager
            ? result.hostile : result.passive)++;
    }
    return result;
}
std::vector<RenderCuboid> SurvivalWorld::renderCuboids() const {
    std::vector<RenderCuboid> out;
    renderCuboids(out);
    return out;
}
void SurvivalWorld::renderCuboids(std::vector<RenderCuboid>& out) const {renderCuboids(out,{0,0,0},std::numeric_limits<float>::infinity());}
void SurvivalWorld::renderCuboids(std::vector<RenderCuboid>& out,const glm::vec3& camera,float distance) const {
    auto within=[&](glm::vec3 p){const auto d=p-camera;return glm::dot(d,d)<=(distance+4)*(distance+4);};
    out.clear();
    out.reserve(std::min<std::size_t>(2048,animals_.size()*6+experienceOrbs_.size()+arrows_.size()));
    for (const auto& a : animals_) {
        if (isBillboard(a.type) || !within(a.position))
            continue;
        float baby = a.age < 0 ? .55f : 1,
              death = a.deathTimer > 0 ? std::max(.1f, a.deathTimer / .65f) : 1;
        if(a.type==AnimalType::Villager){
            appendVillagerModel(out,a.position,baby*death,a.modelYaw,a.gait,a.modelMotion,a.modelClock,a.villageJob,a.villageRoutine,a.villageTalking,a.villageWorking,a.hurtFlash);
            continue;
        }
        if (a.type == AnimalType::Pillager) {
            appendPillagerModel(out, a, death);
            continue;
        }
        if(a.type==AnimalType::Pig||a.type==AnimalType::Cow){
            appendLivestockModel(out,a.position,baby*death,a.modelYaw,a.gait,a.modelMotion,a.modelClock,a.type==AnimalType::Cow,a.grounded,a.hurtFlash);
            continue;
        }
        if(a.type==AnimalType::Chicken) {
            const float scale=baby*death;
            const glm::vec3 forward=glm::length(a.heading)>.01f?glm::vec3(a.heading.x,0,a.heading.y):glm::vec3(0,0,1);
            const glm::vec3 side(-forward.z,0,forward.x);
            auto part=[&](glm::vec3 offset,glm::vec3 size,glm::vec3 color){if(a.hurtFlash>0)color=glm::mix(color,glm::vec3(1,.1f,.1f),.65f);out.push_back({a.position+(side*offset.x+glm::vec3(0,offset.y,0)+forward*offset.z)*scale,size*scale,color});};
            const float flap=std::sin(a.gait)*.05f;
            part({0,.35f,0},{.42f,.38f,.48f},{.88f,.86f,.74f});
            part({0,.64f,.17f},{.25f,.30f,.25f},{.97f,.94f,.82f});
            part({0,.62f,.34f},{.17f,.09f,.16f},{.92f,.57f,.10f});
            part({0,.51f,.25f},{.10f,.12f,.10f},{.73f,.12f,.10f});
            part({0,.81f,.16f},{.10f,.07f,.13f},{.77f,.14f,.11f});
            part({-.24f,.37f+flap,0},{.10f,.22f,.33f},{.71f,.71f,.62f});
            part({.24f,.37f-flap,0},{.10f,.22f,.33f},{.76f,.75f,.66f});
            for(int j:{-1,1}) {
                const float step=glm::dot(a.heading,a.heading)>.01f?std::sin(a.gait+j)*.035f:0;
                part({j*.10f,.10f,.04f+step},{.05f,.22f,.05f},{.85f,.56f,.13f});
                part({j*.135f,.68f,.27f},{.035f,.045f,.035f},{.09f,.08f,.06f});
            }
            continue;
        }
        glm::vec3 c =
            a.type == AnimalType::Cow
                ? glm::vec3(.35f, .2f, .12f)
                : (a.type == AnimalType::Pig
                       ? glm::vec3(.95f, .55f, .6f)
                       : (a.type == AnimalType::Sheep ? glm::vec3(.9f)
                       : a.type == AnimalType::Villager ? glm::vec3(.60f, .44f, .28f)
                       : glm::vec3(.38f)));
        if (a.hurtFlash > 0)
            c = glm::mix(c, glm::vec3(1, .04f, .03f), .8f);
        if(a.type==AnimalType::Sheep && a.sheared)c=glm::vec3(.63f,.53f,.43f);
        float scale = baby * death;
        out.push_back(
            {a.position + glm::vec3(0, .55f * scale, 0), glm::vec3(1, .85f, .55f) * scale, c});
        glm::vec2 facing=a.heading;
        if(a.type==AnimalType::Villager&&a.memoryTimer>0&&a.fleeTimer<=0&&glm::dot(facing,facing)<.01f){auto d=glm::vec2(a.rememberedTarget.x-a.position.x,a.rememberedTarget.z-a.position.z);if(glm::dot(d,d)>.01f)facing=glm::normalize(d);}
        out.push_back({a.position + glm::vec3(facing.x * .42f, .75f * scale, facing.y * .42f),
                       glm::vec3(.55f) * scale,
                       c * 1.08f});
        for (int j = 0; j < 4; ++j)
            out.push_back(
                {a.position +
                     glm::vec3((j < 2 ? -.3f : .3f) * scale, .18f, (j % 2 ? -.22f : .22f) * scale),
                 glm::vec3(.16f, .48f, .16f) * scale,
                 c * .75f});
    }
    for (const auto& o : experienceOrbs_)if(within(o.position))
        out.push_back({o.position, glm::vec3(.14f), {.35f, 1, .08f}});
    for (const Arrow& arrow : arrows_)if(within(arrow.position))
        out.push_back({arrow.position, glm::vec3(.055f, .48f, .055f),
                       glm::vec3(.34f, .24f, .14f), arrow.velocity});

}
std::vector<RenderBillboard> SurvivalWorld::renderBillboards() const {
    std::vector<RenderBillboard> out;
    renderBillboards(out);
    return out;
}
void SurvivalWorld::renderBillboards(std::vector<RenderBillboard>& out) const {
    out.clear();
    for (const Animal& a : animals_)
        if (isBillboard(a.type) && a.deathTimer >= 0.0f)
            out.push_back({a.position, static_cast<std::uint8_t>(billboardIndex(a.type)), a.hurtFlash,
                           a.deathTimer > 0.0f ? std::clamp(a.deathTimer / .65f, 0.0f, 1.0f) : 1.0f});

}
std::vector<RenderItemSprite> SurvivalWorld::renderItemSprites() const {
    std::vector<RenderItemSprite> out;
    renderItemSprites(out);
    return out;
}
void SurvivalWorld::renderItemSprites(std::vector<RenderItemSprite>& out) const {renderItemSprites(out,{0,0,0},std::numeric_limits<float>::infinity());}
void SurvivalWorld::renderItemSprites(std::vector<RenderItemSprite>& out,const glm::vec3& camera,float distance) const {
    out.clear();
    out.reserve(std::min<std::size_t>(1024,drops_.size()));
    for (const auto& d : drops_)if(glm::dot(d.position-camera,d.position-camera)<=(distance+1)*(distance+1))
        out.push_back({d.position, d.stack.item, .42f});

}
void SurvivalWorld::mapReferences(std::unordered_set<std::uint32_t>& refs) const {
    for(const auto& d:drops_)if(d.stack.item==Item::FilledMap && d.stack.identity)refs.insert(d.stack.identity);
}
bool SurvivalWorld::save(const std::string& p, std::uint32_t seed) const {
    if(animals_.size()>SaveValidation::MaxMobs || drops_.size()>SaveValidation::MaxDrops || spawnedStructureMarkers_.size()>SaveValidation::MaxMarkers)return false;
    for(const auto& a:animals_)if(a.deathTimer<=0 && (!SaveValidation::position(a.position) || !std::isfinite(a.health) || a.health<=0 || a.health>20 || !std::isfinite(a.age) || a.age < -1000000 || a.age>1000000000 || int(a.type)<0 || int(a.type)==3 || (int(a.type)>=6+BillboardMobCount && a.type!=AnimalType::Chicken)))return false;
    for(const auto& a:animals_)if(a.deathTimer<=0 && (!std::isfinite(a.resourceTimer)||a.resourceTimer<0||a.resourceTimer>600||!std::isfinite(a.woolTimer)||a.woolTimer<0||a.woolTimer>180||!std::isfinite(a.loveTimer)||a.loveTimer<0||a.loveTimer>30||!std::isfinite(a.breedingCooldown)||a.breedingCooldown<0||a.breedingCooldown>300))return false;
    for(const auto& a:animals_)if(a.deathTimer<=0&&a.relicEncounter&&(!validRelicEncounterTag(a.relicEncounter)||a.type!=AnimalType::Pillager||!a.persistent))return false;
    {std::set<std::uint32_t> ids;for(const auto& a:animals_)if(a.deathTimer<=0&&a.villagerId&&(a.type!=AnimalType::Villager||a.villagerId>8192||!ids.insert(a.villagerId).second))return false;}
    for(const auto& d:drops_)if(!SaveValidation::position(d.position) || !SaveValidation::velocity(d.velocity) || !SaveValidation::stack(d.stack) || !std::isfinite(d.age) || d.age<0 || !std::isfinite(d.pickupDelay) || d.pickupDelay<0)return false;
    return SaveFile::write(p, std::ios::binary, [&](std::ofstream& f) {
    f.write(MobMagic, 8);
    wr(f, seed);
    std::uint32_t n = static_cast<std::uint32_t>(std::count_if(
        animals_.begin(), animals_.end(), [](const Animal& a) { return a.deathTimer <= 0; }));
    wr(f, n);
    for (const auto& a : animals_)
        if (a.deathTimer <= 0) {
            std::uint8_t type = 0;
            switch (a.type) {
            case AnimalType::Cow: type = 0; break;
            case AnimalType::Pig: type = 1; break;
            case AnimalType::Sheep: type = 2; break;
            case AnimalType::Chicken: type = 10; break;
            case AnimalType::Villager: type = 4; break;
            case AnimalType::Pillager: type = 5; break;
            default:
                if (isBillboard(a.type)) type = static_cast<std::uint8_t>(a.type);
                break;
            }
            wr(f, type);
            wr(f, a.position);
            wr(f, a.health);
            wr(f, a.age);
        }
    const std::uint32_t markerCount =
        static_cast<std::uint32_t>(spawnedStructureMarkers_.size());
    wr(f, markerCount);
    for (std::uint64_t id : spawnedStructureMarkers_)
        wr(f, id);
    // Filename identities survive changes to sprite ordering between releases.
    f.write("BID1", 4);
    wr(f, n);
    for (const Animal& a : animals_) if (a.deathTimer <= 0) {
        const std::string name = isBillboard(a.type)
            ? billboardMobName(billboardIndex(a.type)) : std::string{};
        const auto length = static_cast<std::uint8_t>(name.size());
        wr(f, length);
        f.write(name.data(), length);
    }
    f.write("DRP2",4);
    wr(f,std::uint32_t(drops_.size()));
    for(const auto& d:drops_){wr(f,d.position);wr(f,d.velocity);wr(f,d.stack.item);wr(f,d.stack.count);wr(f,d.stack.durability);wr(f,d.stack.identity);wr(f,d.age);wr(f,d.pickupDelay);}
    f.write("PST1",4);wr(f,n);
    for(const auto& a:animals_)if(a.deathTimer<=0)wr(f,std::uint8_t(a.persistent));
    f.write("HUS1",4);wr(f,n);
    for(const auto& a:animals_)if(a.deathTimer<=0){wr(f,std::uint8_t(a.sheared));wr(f,a.resourceTimer);wr(f,a.woolTimer);wr(f,a.loveTimer);wr(f,a.breedingCooldown);}
    if(std::any_of(animals_.begin(),animals_.end(),[](const Animal& a){return a.deathTimer<=0&&a.relicEncounter;})){
        f.write("ENC1",4);wr(f,n);for(const auto& a:animals_)if(a.deathTimer<=0)wr(f,a.relicEncounter);
    }
    if(std::any_of(animals_.begin(),animals_.end(),[](const Animal& a){return a.deathTimer<=0&&a.villagerId;})){
        f.write("VIN1",4);wr(f,n);for(const auto& a:animals_)if(a.deathTimer<=0)wr(f,a.villagerId);
    }
    return !!f;
    });
}
bool SurvivalWorld::load(const std::string& p, std::uint32_t seed) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        return false;
    char m[8]{};
    std::uint32_t stored = 0, n = 0;
    f.read(m, 8);
    if (std::memcmp(m, MobMagic, 8) || !rd(f, stored) || stored != seed || !rd(f, n) || n > SaveValidation::MaxMobs)
        return false;
    std::vector<Animal> loaded;
    std::vector<std::uint32_t> recordIndices;
    decltype(spawnedChunks_) loadedSpawnedChunks;
    decltype(spawnedStructureMarkers_) loadedMarkers;
    for (std::uint32_t k = 0; k < n; ++k) {
        std::uint8_t type;
        Animal a;
        if (!rd(f, type) || !rd(f, a.position) || !rd(f, a.health) || !rd(f, a.age))
            return false;
        switch (type) {
        case 0: a.type = AnimalType::Cow; break;
        case 1: a.type = AnimalType::Pig; break;
        case 2: a.type = AnimalType::Sheep; break;
        case 3: continue; // Retired Wolf from an older save.
        case 4: a.type = AnimalType::Villager; break;
        case 5: a.type = AnimalType::Pillager; break;
        case 10: a.type = AnimalType::Chicken; break;
        default:
            if (type < 6 || type >= 6 + BillboardMobCount) return false;
            a.type = static_cast<AnimalType>(type);
            break;
        }
        if(!SaveValidation::position(a.position) || !std::isfinite(a.health) || a.health<=0 || a.health>20 || !std::isfinite(a.age) || a.age < -1000000 || a.age>1000000000)return false;
        a.home = a.position;
        // Legacy records cannot distinguish natural from bred/persistent animals.
        // Preserve them conservatively; PST1 below restores exact newer flags.
        a.persistent = true;
        recordIndices.push_back(k);
        loaded.push_back(a);
        if (!isBillboard(a.type) && a.type != AnimalType::Pillager) {
            loadedSpawnedChunks.insert(
                chunkKey(static_cast<int>(std::floor(a.position.x / CHUNK_SIZE)),
                         static_cast<int>(std::floor(a.position.z / CHUNK_SIZE))));
        }
    }
    // The marker section was appended after the original mob records. Old
    // MOB1 files end here and remain readable without migration.
    if (f.peek() != std::char_traits<char>::eof()) {
        std::uint32_t markerCount = 0;
        if (!rd(f, markerCount) || markerCount > SaveValidation::MaxMarkers)
            return false;
        for (std::uint32_t index = 0; index < markerCount; ++index) {
            std::uint64_t id = 0;
            if (!rd(f, id)) return false;
            loadedMarkers.insert(id);
        }
        if (f.peek() != std::char_traits<char>::eof()) {
            char identityMagic[4]{};
            std::uint32_t identityCount = 0;
            f.read(identityMagic, 4);
            const bool legacyVariants = std::memcmp(identityMagic, "VAR1", 4) == 0;
            const bool namedTypes = std::memcmp(identityMagic, "BID1", 4) == 0;
            if ((!legacyVariants && !namedTypes) || !rd(f, identityCount) ||
                identityCount != n)
                return false;
            std::size_t loadedIndex = 0;
            for (std::uint32_t record = 0; record < n; ++record) {
                std::uint8_t value = 0;
                if (!rd(f, value)) return false;
                std::string name;
                if (namedTypes) {
                    name.resize(value);
                    f.read(name.data(), value);
                    if (!f) return false;
                }
                if (loadedIndex < recordIndices.size() && recordIndices[loadedIndex] == record) {
                    Animal& animal = loaded[loadedIndex++];
                    if (legacyVariants && isBillboard(animal.type))
                        animal.type = billboardType(value < BillboardMobCount ? value : 0);
                    if (namedTypes && !name.empty()) {
                        for (std::size_t sprite = 0; sprite < BillboardMobCount; ++sprite)
                            if (name == billboardMobName(sprite)) {
                                animal.type = billboardType(sprite);
                                break;
                            }
                    }
                }
            }
        }
    }
    std::vector<Drop> loadedDrops;
    if(f.peek()!=std::char_traits<char>::eof()){
        char marker[4]{};f.read(marker,4);std::uint32_t count;
        const bool wideDrops=std::memcmp(marker,"DRP2",4)==0;
        if((!wideDrops && std::memcmp(marker,"DRP1",4))||!rd(f,count)||count>SaveValidation::MaxDrops)return false;
        for(unsigned k=0;k<count;++k){Drop d;
            std::uint16_t dropId=0;
            if(!rd(f,d.position)||!rd(f,d.velocity)||!f.read(reinterpret_cast<char*>(&dropId),wideDrops?2:1)||(!wideDrops && dropId>=206)||!itemFromSaveId(dropId,d.stack.item)||!rd(f,d.stack.count)||!rd(f,d.stack.durability)||!rd(f,d.stack.identity)||!rd(f,d.age)||!rd(f,d.pickupDelay)||
                !SaveValidation::stack(d.stack)||!SaveValidation::position(d.position)||!SaveValidation::velocity(d.velocity)||!std::isfinite(d.age)||d.age<0||!std::isfinite(d.pickupDelay)||d.pickupDelay<0) return false;
            loadedDrops.push_back(d);
        }
    }
    if(f.peek()!=std::char_traits<char>::eof()){
        char extension[4]{};std::uint32_t count=0;f.read(extension,4);
        if(std::memcmp(extension,"PST1",4)||!rd(f,count)||count!=n)return false;
        std::size_t index=0;
        for(unsigned k=0;k<n;++k){std::uint8_t persistent=0;if(!rd(f,persistent)||persistent>1)return false;
            if(index<recordIndices.size() && recordIndices[index]==k)loaded[index++].persistent=persistent!=0;
        }
    }
    if(f.peek()!=std::char_traits<char>::eof()) {
        char extension[4]{};std::uint32_t count=0;f.read(extension,4);
        if(std::memcmp(extension,"HUS1",4)||!rd(f,count)||count!=n)return false;
        std::size_t index=0;
        for(unsigned k=0;k<n;++k) {
            std::uint8_t sheared=0;float resource=0,wool=0,love=0,breed=0;
            if(!rd(f,sheared)||sheared>1||!rd(f,resource)||!rd(f,wool)||!rd(f,love)||!rd(f,breed)||!std::isfinite(resource)||resource<0||resource>600||!std::isfinite(wool)||wool<0||wool>180||!std::isfinite(love)||love<0||love>30||!std::isfinite(breed)||breed<0||breed>300)return false;
            if(index<recordIndices.size() && recordIndices[index]==k) {auto& a=loaded[index++];a.sheared=sheared;a.resourceTimer=resource;a.woolTimer=wool;a.loveTimer=love;a.breedingCooldown=breed;}
        }
    }
    if(f.peek()!=std::char_traits<char>::eof()&&([&]{auto p=f.tellg();char tag[4]{};f.read(tag,4);const bool match=f&&std::memcmp(tag,"ENC1",4)==0;f.clear();f.seekg(p);return match;})()){
        char tag[4];std::uint32_t count=0;f.read(tag,4);if(!f||std::memcmp(tag,"ENC1",4)||!rd(f,count)||count!=n)return false;
        std::size_t index=0;for(unsigned k=0;k<n;++k){std::uint64_t id=0;if(!rd(f,id))return false;if(index<recordIndices.size()&&recordIndices[index]==k){auto& a=loaded[index++];if(id&&(!validRelicEncounterTag(id)||a.type!=AnimalType::Pillager||!a.persistent))return false;a.relicEncounter=id;}}
    }
    if(f.peek()!=std::char_traits<char>::eof()){
        char tag[4]{};std::uint32_t count=0;if(!f.read(tag,4)||std::memcmp(tag,"VIN1",4)||!rd(f,count)||count!=n)return false;
        std::set<std::uint32_t> ids;std::size_t index=0;for(unsigned k=0;k<n;++k){std::uint32_t id=0;if(!rd(f,id)||id>8192||(id&&!ids.insert(id).second))return false;if(index<recordIndices.size()&&recordIndices[index]==k){auto& a=loaded[index++];if(id&&a.type!=AnimalType::Villager)return false;a.villagerId=id;}else if(id)return false;}
    }
    if(f.peek()!=std::char_traits<char>::eof())return false;
    drops_=std::move(loadedDrops);
    animals_ = std::move(loaded);villagerIndex_.clear();
    arrows_.clear();
    explosionEffects_.clear();
    spawnedChunks_ = std::move(loadedSpawnedChunks);
    spawnedStructureMarkers_ = std::move(loadedMarkers);
    return true;
}
bool SurvivalWorld::runCombatSelfTest(World& sourceWorld, Player& p, Inventory& i, std::string& report) {
    (void)sourceWorld;
    (void)p;
    (void)i;
    Inventory combatInventory;
    combatInventory.clear();
    World w(seed_);
    w.generate(4, glm::vec3(.5f, 80.0f, .5f));
    w.setSimulationDistance(4);
    for (int x : {-2, 0, 16, 22})
        for (int z : {-2, 0, 3}) w.prepareSpawnTerrain({float(x), 241, float(z)});
    // Controlled combat lane: a natural spawn can face a tree or lie in an
    // unloaded distant region. Ray tests must not depend on that geography.
    w.fillBlocks({-4,239,-6},{4,239,3},Block::Stone);
    w.fillBlocks({-4,240,-6},{4,244,3},Block::Air);
    Player testPlayer({.5f,240,.5f});
    auto oldAnimals = animals_;
    auto oldDrops = drops_;
    auto oldOrbs = experienceOrbs_;
    auto oldArrows = arrows_;
    auto oldEffects = explosionEffects_;
    auto oldSpawned = spawnedChunks_;
    animals_.clear();
    drops_.clear();
    experienceOrbs_.clear();
    bool ok = true;
    std::string firstFailure;
    const auto checkCombat = [&](bool passed, const char* scenario) {
        if (!passed && firstFailure.empty()) firstFailure = scenario;
        ok &= passed;
    };
    float hitDistance = 0.0f;
    const glm::vec3 boxMin(-BillboardMobHalfWidth, 0.0f, -BillboardMobHalfWidth);
    const glm::vec3 boxMax(BillboardMobHalfWidth, BillboardMobHeight, BillboardMobHalfWidth);
    ok &= rayBox({0, BillboardMobHeight - .01f, -2}, {0, 0, 1},
                 boxMin, boxMax, 5, hitDistance) &&
          !rayBox({0, BillboardMobHeight + .01f, -2}, {0, 0, 1},
                  boxMin, boxMax, 5, hitDistance) &&
          !rayBox({BillboardMobHalfWidth + .01f, .75f, -2}, {0, 0, 1},
                  boxMin, boxMax, 5, hitDistance);
    if (!ok) firstFailure = "billboard hitbox dimensions";
    std::array<AnimalType, 4> types{
        AnimalType::Cow, AnimalType::Pig, AnimalType::Sheep, billboardType(0)};
    std::array<Item, 4> expected{Item::RawBeef, Item::RawPork, Item::Wool, Item::None};
    glm::vec3 origin = testPlayer.cameraPosition(), dir = testPlayer.lookDirection();
    for (int k = 0; k < 4; ++k) {
        Animal a;
        a.type = types[k];
        a.position = origin + dir * 3.f - glm::vec3(0,
            isBillboard(a.type) ? BillboardMobHeight * .5f : .55f, 0);
        a.health = isBillboard(types[k])
            ? billboardMobDefinitions()[billboardIndex(types[k])].health
            : (types[k] == AnimalType::Cow ? 10.f : 8.f);
        animals_.push_back(a);
        MobTarget target = raycastMob(origin, dir, 5, w, 5);
        if (!target.valid() && firstFailure.empty())
            firstFailure = "ray target variant " + std::to_string(k);
        ok &= target.valid();
        while (target.valid() && animals_[target.index].deathTimer <= 0) {
            animals_[target.index].hurtCooldown = 0;
            attackMob(target.index, Item::IronAxe, false, testPlayer.position());
            if (k == 3 && animals_[target.index].deathTimer <= 0)
                ok &= animals_[target.index].hurtFlash > 0.0f;
        }
        if (expected[k] != Item::None) {
            const bool dropped = std::any_of(drops_.begin(), drops_.end(), [&](const Drop& d) {
                return d.stack.item == expected[k];
            });
            if (!dropped && firstFailure.empty()) firstFailure = "drop variant " + std::to_string(k);
            ok &= dropped;
            int before = combatInventory.count(expected[k]);
            for (auto& drop : drops_)
                drop.position = testPlayer.position() + glm::vec3(0, .8f, 0);
            update(0, w, testPlayer, combatInventory, 1);
            const bool picked = combatInventory.count(expected[k]) > before;
            if (!picked && firstFailure.empty()) firstFailure = "pickup variant " + std::to_string(k);
            ok &= picked;
        } else
            ok &= drops_.empty();
        if (!ok && firstFailure.empty()) firstFailure = "target, death, or drops variant " + std::to_string(k);
        animals_.clear();
        drops_.clear();
        experienceOrbs_.clear();
        spawnedChunks_.clear();
    }
    Animal blocked;
    blocked.position = origin + dir * 3.f - glm::vec3(0, .55f, 0);
    animals_.push_back(blocked);
    ok &= !raycastMob(origin, dir, 5, w, 1.5f).valid();
    const auto exposed = raycastMobBeforeBlock(origin, dir, 5.f, 6.f);
    checkCombat(exposed.valid() &&
                !raycastMobBeforeBlock(origin, dir, 5.f, exposed.distance).valid() &&
                raycastMobBeforeBlock(origin, dir, 5.f, exposed.distance + .01f).valid(),
                "shared block ray rejects exact occlusion ties");
    if (!ok && firstFailure.empty()) firstFailure = "ray occlusion";
    animals_.clear();
    Animal hunter;
    hunter.type = billboardType(1); // KitaIkuyo is the melee hunter.
    hunter.position = testPlayer.position() + glm::vec3(1.f, 0, 0);
    hunter.health = 12;
    animals_.push_back(hunter);
    float healthBefore = testPlayer.health();
    updateAnimal(animals_.front(), .02f, w, testPlayer, combatInventory, 0);
    ok &= std::abs((healthBefore - testPlayer.health()) - 2.0f) < .001f;
    const float healthAfterHit = testPlayer.health();
    updateAnimal(animals_.front(), .02f, w, testPlayer, combatInventory, 0);
    ok &= testPlayer.health() == healthAfterHit;
    testPlayer.setCreativeMode(true);
    const float hunterCreativeHealth = testPlayer.health();
    animals_.front().attackCooldown = 0.0f;
    updateAnimal(animals_.front(), .02f, w, testPlayer, combatInventory, 0);
    ok &= testPlayer.health() == hunterCreativeHealth;
    testPlayer.setCreativeMode(false);
    testPlayer.setSpectatorMode(true);
    const float spectatorHealth = testPlayer.health();
    updateAnimal(animals_.front(), .02f, w, testPlayer, combatInventory, 0);
    ok &= testPlayer.health() == spectatorHealth;
    if (!ok && firstFailure.empty()) firstFailure = "hostile melee";
    animals_.clear();
    const glm::vec3 sparringPosition(.5f, 220.01f, .5f);
    w.fillBlocks({-5,219,-6},{10,219,6},Block::Stone);
    w.fillBlocks({-5,220,-6},{10,223,6},Block::Air);
    Player pillagerVictim(sparringPosition);
    Animal pillager;
    pillager.type = AnimalType::Pillager;
    pillager.position = sparringPosition + glm::vec3(0, 0, -1.25f);
    pillager.home = pillager.position;
    pillager.health = 14.0f;
    pillager.grounded = true;
    animals_.push_back(pillager);
    const auto pillagerTick = [&](Player& target, int frames) {
        for (int frame = 0; frame < frames; ++frame)
            updateAnimal(animals_.front(), .025f, w, target, combatInventory, 1.0f);
    };
    pillagerTick(pillagerVictim, 8);
    checkCombat(pillagerVictim.health() == 20.0f, "pillager windup gives reaction time");
    pillagerTick(pillagerVictim, 12);
    checkCombat(pillagerVictim.health() < 20.0f, "pillager strikes after windup");
    const float afterPillagerStrike = pillagerVictim.health();
    pillagerTick(pillagerVictim, 20);
    checkCombat(pillagerVictim.health() == afterPillagerStrike, "pillager has attack recovery");

    animals_.front() = pillager;
    Player dodgingVictim(sparringPosition);
    pillagerTick(dodgingVictim, 8);
    dodgingVictim.teleport(sparringPosition + glm::vec3(0, 0, 2));
    pillagerTick(dodgingVictim, 12);
    checkCombat(dodgingVictim.health() == 20.0f, "moving out of a pillager's reach avoids its strike");

    animals_.front() = pillager;
    Player coveredVictim(sparringPosition);
    pillagerTick(coveredVictim, 8);
    w.setBlock(0, 221, -1, Block::Glass);
    pillagerTick(coveredVictim, 12);
    checkCombat(coveredVictim.health() == 20.0f, "glass cover stops an already telegraphed strike");
    w.setBlock(0, 221, -1, Block::Air);

    animals_.front() = pillager;
    Player shieldingVictim(sparringPosition);
    Inventory pillagerShield;
    pillagerShield.add(Item::Shield, 1, 100);
    pillagerShield.equipFromSlot(0);
    shieldingVictim.setEquipment(&pillagerShield);
    shieldingVictim.setBlocking(true);
    pillagerTick(shieldingVictim, 20);
    checkCombat(shieldingVictim.health() == 20.0f && pillagerShield.equipment(4).durability < 100,
                "a frontal shield blocks a pillager strike");

    animals_.front() = pillager;
    Player interruptingVictim(sparringPosition);
    pillagerTick(interruptingVictim, 8);
    const auto heavyHit = attackMob(0, Item::WoodAxe, false, interruptingVictim.position());
    // Keep the wall behind the raider from influencing this timing check.
    animals_.front().velocity = {};
    pillagerTick(interruptingVictim, 12);
    checkCombat(heavyHit.hit && interruptingVictim.health() == 20.0f,
                "an axe interrupts a pillager windup");

    animals_.front() = pillager;
    Player creativePillagerVictim(sparringPosition);
    creativePillagerVictim.setCreativeMode(true);
    pillagerTick(creativePillagerVictim, 24);
    checkCombat(creativePillagerVictim.health() == 20.0f, "Creative remains immune to pillagers");

    animals_.front() = pillager;
    const glm::vec3 rayOrigin = pillager.position + glm::vec3(0, 1.45f, 2);
    const MobTarget standingTarget = raycastMob(rayOrigin, {0, 0, -1}, 2, w, 2);
    checkCombat(standingTarget.valid() && std::abs(standingTarget.distance - 1.7f) < .001f,
                "the upper pillager body is targetable at its surface");

    Animal sheep;
    sheep.type = AnimalType::Sheep;
    sheep.age = -10;
    sheep.position = sparringPosition + glm::vec3(0, 0, -2);
    animals_.front() = sheep;
    const MobTarget sheepEdge = raycastMob(sparringPosition + glm::vec3(0, .55f, 0),
                                          {0, 0, -1}, 1.7f, w, 1.7f);
    checkCombat(sheepEdge.valid() && std::abs(sheepEdge.distance - 1.62f) < .001f,
                "melee reach uses the front of a young animal's actual hit volume");

    // A two-block wall requires a side route and a temporarily longer path.
    w.fillBlocks({4,220,-2},{4,221,2},Block::Stone);
    animals_.front() = pillager;
    auto& routingPillager = animals_.front();
    routingPillager.position = routingPillager.home = {2.5f, 220.01f, .5f};
    Player routeTarget({7.5f, 220.01f, .5f});
    routingPillager.rememberedTarget = routeTarget.position();
    routingPillager.memoryTimer = 6.0f;
    for (int tick = 0; tick < 190; ++tick)
        update(.025f, w, routeTarget, combatInventory, 1.0f);
    checkCombat(routingPillager.position.x > 5.3f && std::abs(routingPillager.position.y - 220.f) < .1f,
                "pillager follows a side route around a wall");
    w.fillBlocks({4,220,-2},{4,221,2},Block::Air);

    // Exercise each role against a clear high-altitude test lane. The terrain
    // checks below remain local to this temporary smoke-test world.
    const glm::vec3 lane(0.5f, 248.0f, 0.5f);
    for (std::size_t index = 0; index < BillboardMobCount; ++index) {
        const auto& definition = billboardMobDefinitions()[index];
        const BillboardBehavior expectedBehavior = index == 0
            ? BillboardBehavior::ExplosiveChase : index == 1
            ? BillboardBehavior::MeleeChase : index == 2
            ? BillboardBehavior::RangedAttack : BillboardBehavior::WallClimbLunge;
        ok &= definition.behavior == expectedBehavior;
    }
    if (!ok && firstFailure.empty()) firstFailure = "billboard role definitions";
    animals_.clear();
    Player distantVictim(lane);
    Animal longHunter;
    longHunter.type = billboardType(1);
    longHunter.position = lane + glm::vec3(30, 0, 0);
    animals_.push_back(longHunter);
    updateAnimal(animals_.front(), .02f, w, distantVictim, combatInventory, 0);
    ok &= animals_.front().memoryTimer > 0.0f;
    if (!ok && firstFailure.empty()) firstFailure = "35-block hunter detection";
    animals_.clear();
    arrows_.clear();
    Player blastVictim(lane);
    Animal exploder;
    exploder.type = billboardType(0);
    exploder.position = lane + glm::vec3(2, 0, 0);
    exploder.thinkTimer = 4.0f;
    animals_.push_back(exploder);
    const float initialHealth = blastVictim.health();
    updateAnimal(animals_.front(), .8f, w, blastVictim, combatInventory, 0);
    ok &= blastVictim.health() == initialHealth && animals_.front().fuseTimer > .7f;
    // Knockback/retreat cancels an unfinished fuse.
    blastVictim.teleport(lane + glm::vec3(12, 0, 0));
    updateAnimal(animals_.front(), .5f, w, blastVictim, combatInventory, 0);
    ok &= animals_.front().fuseTimer == 0.0f;
    blastVictim.teleport(lane);
    animals_.front().position = lane + glm::vec3(2, 0, 0);
    const glm::ivec3 softBlock(4, 248, 0);
    w.setBlock(softBlock.x, softBlock.y, softBlock.z, Block::Dirt);
    updateAnimal(animals_.front(), 1.6f, w, blastVictim, combatInventory, 0);
    ok &= animals_.front().deathTimer < 0 && blastVictim.health() < initialHealth &&
          !explosionEffects_.empty() && w.getBlock(softBlock.x, softBlock.y, softBlock.z) == Block::Air;
    if (!ok && firstFailure.empty()) firstFailure = "explosive fuse, damage, or terrain";
    Player creativeVictim(lane);
    creativeVictim.setCreativeMode(true);
    detonate(lane + glm::vec3(2, .75f, 0), w, creativeVictim);
    ok &= creativeVictim.health() == 20.0f;
    Player spectatorVictim(lane);
    spectatorVictim.setSpectatorMode(true);
    detonate(lane + glm::vec3(2, .75f, 0), w, spectatorVictim);
    ok &= spectatorVictim.health() == 20.0f;
    if (!ok && firstFailure.empty()) firstFailure = "explosion creative or spectator immunity";
    animals_.clear();
    explosionEffects_.clear();
    const glm::vec3 shieldOrigin(10.5f, 248.5f, .5f);
    const glm::vec3 shieldTarget(12.5f, 248.5f, .5f);
    w.setBlock(11, 248, 0, Block::Stone);
    ok &= explosionExposure(w, shieldOrigin, shieldTarget) < .5f;
    w.setBlock(11, 248, 0, Block::Air);
    if (!ok && firstFailure.empty()) firstFailure = "explosion obstruction";

    Player rangedVictim(lane);
    Animal archer;
    archer.type = billboardType(2);
    archer.position = lane + glm::vec3(0, 0, 8);
    archer.thinkTimer = 4.0f;
    animals_.push_back(archer);
    updateAnimal(animals_.front(), .02f, w, rangedVictim, combatInventory, 0);
    const bool shotSpawned = arrows_.size() == 1 && rangedVictim.health() == 20.0f;
    const auto projectileModels = renderCuboids();
    ok &= shotSpawned && !projectileModels.empty() &&
          glm::length(projectileModels.back().direction) > 1.0f;
    updateArrows(.6f, w, rangedVictim);
    const bool shotHit = rangedVictim.health() < 20.0f && arrows_.empty();
    ok &= shotHit;
    arrows_.clear();
    Player shieldedVictim(lane);
    for (int y = 248; y <= 250; ++y)
        w.setBlock(0, y, 4, Block::Stone);
    arrows_.push_back({lane + glm::vec3(0, 1.1f, 8), glm::vec3(0, 0, -17)});
    updateArrows(.6f, w, shieldedVictim);
    const bool shotBlocked = shieldedVictim.health() == 20.0f && arrows_.empty();
    ok &= shotBlocked;
    for (int y = 248; y <= 250; ++y)
        w.setBlock(0, y, 4, Block::Air);
    Player wallBehindVictim(lane);
    w.setBlock(0, 249, -1, Block::Stone);
    arrows_.push_back({lane + glm::vec3(0, 1.1f, .8f),
                       glm::vec3(0, 0, -100.0f)});
    updateArrows(.025f, w, wallBehindVictim);
    const bool playerBeforeWall = wallBehindVictim.health() == 17.0f && arrows_.empty();
    w.setBlock(0, 249, -1, Block::Air);
    ok &= playerBeforeWall;
    if (!ok && firstFailure.empty()) firstFailure = "ranged projectile (spawn=" +
        std::to_string(shotSpawned) + ", hit=" + std::to_string(shotHit) +
        ", blocked=" + std::to_string(shotBlocked) +
        ", player-first=" + std::to_string(playerBeforeWall) + ")";
    const auto queueSureHit = [&](int count) {
        for (int shot = 0; shot < count; ++shot)
            arrows_.push_back({lane + glm::vec3(0, 1.1f, 2.0f),
                               glm::vec3(0, 0, -17.0f), 0.0f, true,
                               static_cast<std::uint8_t>(billboardType(2))});
    };
    {
        arrows_.clear();Inventory gear;gear.add(Item::Shield,1,100);gear.equipFromSlot(0);
        Player defender(lane);defender.setEquipment(&gear);defender.setBlocking(true);
        for(int shot=0;shot<10;++shot) arrows_.push_back({lane+glm::vec3(0,1.1f,-2),glm::vec3(0,0,17)});
        updateArrows(.15f,w,defender);
        ok &= arrows_.empty() && defender.health()==20 && gear.equipment(4).durability==70 && glm::length(defender.velocity())==0;
        Player rear(lane);rear.setEquipment(&gear);rear.setBlocking(true);queueSureHit(1);updateArrows(.15f,w,rear);
        ok &= rear.health()==17 && gear.equipment(4).durability==70;
        Inventory armor;
        for(int part=0;part<4;++part) {armor.add(static_cast<Item>(int(Item::IronHelmet)+part));armor.equipFromSlot(0);}
        Player armored(lane);armored.setEquipment(&armor);queueSureHit(1);updateArrows(.15f,w,armored);
        ok &= std::abs(armored.health()-18.62f)<.001f && armor.equipment(0).durability==Inventory::maxDurability(Item::IronHelmet)-1;
        if(!ok && firstFailure.empty()) firstFailure="Shield/armor real projectile routing";
    }
    for (int count : {1, 2, 3, 5, 10}) {
        arrows_.clear();
        Player volleyVictim(lane);
        queueSureHit(count);
        updateArrows(.15f, w, volleyVictim);
        const float expectedHealth = std::max(0.0f, 20.0f - count * 3.0f);
        const bool volleyPassed = std::abs(volleyVictim.health() - expectedHealth) < .001f &&
                                  volleyVictim.isDead() == (expectedHealth == 0.0f) &&
                                  (count > 5 || arrows_.empty());
        if (!volleyPassed && firstFailure.empty())
            firstFailure = "projectile volley " + std::to_string(count) +
                " dealt " + std::to_string(20.0f - volleyVictim.health());
        ok &= volleyPassed;
        if (count <= 5) {
            const float afterHit = volleyVictim.health();
            updateArrows(.15f, w, volleyVictim);
            ok &= arrows_.empty() && volleyVictim.health() == afterHit;
        }
    }
    arrows_.clear();
    Player massVolleyVictim(lane);
    queueSureHit(64); // The active projectile safety limit, with lethal damage.
    updateArrows(.15f, w, massVolleyVictim);
    ok &= massVolleyVictim.isDead() && massVolleyVictim.health() == 0.0f &&
          arrows_.size() <= 64;
    if (!ok && firstFailure.empty()) firstFailure = "mass projectile volley";
    arrows_.clear();
    Player twoArchersVictim(lane);
    animals_.clear();
    for (int offset : {7, 8}) {
        Animal source;
        source.type = billboardType(2);
        source.position = lane + glm::vec3(0, 0, static_cast<float>(offset));
        source.thinkTimer = 4.0f;
        animals_.push_back(source);
        updateAnimal(animals_.back(), .02f, w, twoArchersVictim, combatInventory, 0);
    }
    const bool twoSourcesFired = arrows_.size() == 2;
    for (Arrow& shot : arrows_) {
        shot.position = lane + glm::vec3(0, 1.1f, 2.0f);
        shot.velocity = {0, 0, -17.0f};
    }
    updateArrows(.15f, w, twoArchersVictim);
    ok &= twoSourcesFired && twoArchersVictim.health() == 14.0f;
    if (!ok && firstFailure.empty()) firstFailure = "arrows from two NijikaIjichi";
    animals_.clear();
    arrows_.clear();
    Player staggeredVictim(lane);
    for (float interval : {.005f, .1f}) {
        arrows_.push_back({lane + glm::vec3(0, 1.1f, .35f),
                           glm::vec3(0, 0, -17.0f)});
        updateArrows(interval, w, staggeredVictim);
    }
    ok &= std::abs(staggeredVictim.health() - 14.0f) < .001f;
    if (!ok && firstFailure.empty()) firstFailure = "staggered projectile hits";
    arrows_.clear();
    Player immuneVictim(lane);
    immuneVictim.setCreativeMode(true);
    queueSureHit(3);
    updateArrows(.15f, w, immuneVictim);
    ok &= immuneVictim.health() == 20.0f;
    arrows_.clear();
    immuneVictim.setCreativeMode(false);
    immuneVictim.setSpectatorMode(true);
    queueSureHit(3);
    updateArrows(.15f, w, immuneVictim);
    ok &= immuneVictim.health() == 20.0f;
    arrows_.clear();
    Player cooldownVictim(lane);
    cooldownVictim.damage(2.0f);
    cooldownVictim.damage(2.0f); // Repeated contact remains protected.
    cooldownVictim.damage(3.0f, PlayerDamageSource::Projectile);
    cooldownVictim.damage(2.0f); // Projectile hits do not remove contact protection.
    ok &= cooldownVictim.health() == 15.0f;
    if (!ok && firstFailure.empty()) firstFailure = "projectile immunity or contact cooldown";
    w.setBlock(0, 247, 0, Block::Stone);
    Player fallingVictim(lane + glm::vec3(0, 6.0f, 0));
    float fallDamage = 0.0f;
    for (int tick = 0; tick < 80 && !fallingVictim.isGrounded(); ++tick) {
        fallingVictim.update(.05f, PlayerInput{}, w);
        fallDamage = std::max(fallDamage, fallingVictim.lastFallDamage());
    }
    ok &= fallDamage > 0.0f && fallingVictim.health() < 20.0f;
    if (!ok && firstFailure.empty()) firstFailure = "fall damage after projectile hits";
    w.setBlock(0, 247, 0, Block::Air);
    animals_.clear();
    Player lungeVictim(lane);
    Animal climber;
    climber.type = billboardType(3);
    climber.position = lane + glm::vec3(4, 0, 0);
    climber.grounded = true;
    climber.thinkTimer = 4.0f;
    animals_.push_back(climber);
    updateAnimal(animals_.front(), .02f, w, lungeVictim, combatInventory, 0);
    ok &= animals_.front().lungeCooldown > 2.0f && animals_.front().velocity.y > 0.0f;
    const float firstLungeCooldown = animals_.front().lungeCooldown;
    updateAnimal(animals_.front(), .02f, w, lungeVictim, combatInventory, 0);
    ok &= animals_.front().lungeCooldown < firstLungeCooldown;
    if (!ok && firstFailure.empty()) firstFailure = "wall climber lunge";
    animals_.clear();
    Player climbTarget(lane + glm::vec3(4.0f, 0, 0));
    climber = Animal{};
    climber.type = billboardType(3);
    climber.position = lane + glm::vec3(1.12f, 0, 0);
    climber.grounded = true;
    climber.memoryTimer = 3.0f;
    climber.rememberedTarget = climbTarget.position();
    w.setBlock(1, 247, 0, Block::Stone);
    for (int y = 248; y <= 250; ++y)
        w.setBlock(2, y, 0, Block::Stone);
    animals_.push_back(climber);
    updateAnimal(animals_.front(), .1f, w, climbTarget, combatInventory, 0);
    const bool climbed = animals_.front().position.y > lane.y + .05f;
    for (int y = 248; y <= 250; ++y)
        w.setBlock(2, y, 0, Block::Air);
    w.setBlock(1, 247, 0, Block::Air);
    animals_.front().lungeCooldown = 2.0f;
    const float climbVelocity = animals_.front().velocity.y;
    updateAnimal(animals_.front(), .1f, w, climbTarget, combatInventory, 0);
    ok &= climbed && animals_.front().velocity.y < climbVelocity;
    if (!ok && firstFailure.empty()) firstFailure = "wall contact climbing (climbed=" +
        std::to_string(climbed) + ", velocity=" +
        std::to_string(animals_.front().velocity.y) + ", prior=" +
        std::to_string(climbVelocity) + ")";
    animals_.clear();

    // Regression lane: collision must use the footprint, swept travel and actual
    // partial-block surfaces at ordinary, LOD and stalled-frame update rates.
    for (int x = -2; x <= 22; ++x)
        for (int z = -2; z <= 3; ++z) {
            for (int y = 239; y <= 254; ++y) w.setBlock(x, y, z, Block::Air);
            w.setBlock(x, 240, z, Block::Stone);
        }
    int terrainPhysicsCases = 0;
    auto checkPhysics = [&](bool passed, const std::string& scenario) {
        ++terrainPhysicsCases;
        ok &= passed;
        if (!passed && firstFailure.empty()) firstFailure = "billboard physics: " + scenario;
    };
    for (float frame : {1.f / 144, 1.f / 60, 1.f / 30, .1f, .2f, .5f}) {
        for (int descent : {0, 1, 4}) {
            for (int y = 241; y < 241 + descent; ++y)
                for (int z = -2; z <= 3; ++z) w.setBlock(0, y, z, Block::Stone);
            glm::vec3 feet(.5f, 241.f + descent, .5f), velocity(0);
            bool grounded = true, clear = true;
            for (int tick = 0; tick < int(std::ceil(3.f / frame)); ++tick) {
                moveBillboard(w, feet, velocity, {1, 0, 0}, frame, false, grounded);
                clear &= !billboardTouchesSolid(w, feet);
            }
            checkPhysics(clear && grounded && std::abs(feet.y - 241.f) < .001f,
                         "flat/descend " + std::to_string(descent) + " dt=" + std::to_string(frame));
            for (int y = 241; y < 241 + descent; ++y)
                for (int z = -2; z <= 3; ++z) w.setBlock(0, y, z, Block::Air);
        }
        // Fast vertical and diagonal knockback crosses several cells, including
        // a chunk boundary. Landing at an edge requires footprint overlap only.
        for (glm::vec3 start : {glm::vec3(15.8f, 251, .5f), glm::vec3(.99f, 251, .99f)}) {
            glm::vec3 feet = start, velocity(0, -60, 0);
            bool grounded = false;
            moveBillboard(w, feet, velocity, {2, 0, 2}, frame, false, grounded);
            for (int tick = 0; tick < int(std::ceil(2.f / frame)); ++tick)
                moveBillboard(w, feet, velocity, {0, 0, 0}, frame, false, grounded);
            checkPhysics(grounded && std::abs(feet.y - 241.f) < .001f &&
                         !billboardTouchesSolid(w, feet), "fast fall/edge/chunk dt=" + std::to_string(frame) + " feet=" + std::to_string(feet.x) + "," + std::to_string(feet.y) + "," + std::to_string(feet.z) + " grounded=" + std::to_string(grounded) + " overlap=" + std::to_string(billboardTouchesSolid(w, feet)));
        }
        w.setBlock(6, 241, 0, Block::WoodenSlab);
        glm::vec3 feet(6.5f, 249, .5f), velocity(0, -40, 0);
        bool grounded = false;
        for (int tick = 0; tick < int(std::ceil(2.f / frame)); ++tick)
            moveBillboard(w, feet, velocity, {0, 0, 0}, frame, false, grounded);
        checkPhysics(grounded && std::abs(feet.y - 241.5f) < .001f &&
                     !billboardTouchesSolid(w, feet), "slab landing dt=" + std::to_string(frame));
        w.setBlock(6, 241, 0, Block::Air);
        // A diagonal fast move must not tunnel through either face of a corner.
        for (int y = 241; y <= 245; ++y) w.setBlock(8, y, 1, Block::Stone);
        feet = {7.5f, 241, 1.5f}; velocity = {0, 0, 0};
        moveBillboard(w, feet, velocity, {30, 0, 1}, frame, false, grounded);
        checkPhysics(!billboardTouchesSolid(w, feet) &&
                     feet.x <= 8.f - BillboardMobHalfWidth + .001f,
                     "wall/corner dt=" + std::to_string(frame));
        for (int y = 241; y <= 245; ++y) w.setBlock(8, y, 1, Block::Air);
    }
    // Only the edge of the body is supported; its center is over air.
    w.setBlock(1, 240, 0, Block::Air);
    glm::vec3 edgeFeet(1.1f, 243, .5f), edgeVelocity(0, -20, 0);
    bool edgeGrounded = false;
    moveBillboard(w, edgeFeet, edgeVelocity, {0, 0, 0}, .5f, false, edgeGrounded);
    checkPhysics(edgeGrounded && std::abs(edgeFeet.y - 241.f) < .001f,
                 "footprint-only support");
    w.setBlock(1, 240, 0, Block::Stone);
    // Probe beyond the resident world, without generating or editing that chunk.
    Animal unloadedProbe;
    unloadedProbe.type = billboardType(1);
    unloadedProbe.position = {100000.5f, 241, 100000.5f};
    checkPhysics(!canNavigateTo(unloadedProbe, w, {1, 0}) &&
                 billboardTouchesSolid(w, unloadedProbe.position), "unloaded navigation");
    int residentEdge = 0;
    while (residentEdge < 256 && w.hasLoadedChunkAt(residentEdge, 0)) residentEdge += CHUNK_SIZE;
    glm::vec3 boundaryFeet(residentEdge - BillboardMobHalfWidth - .1f, 250, .5f);
    const bool boundaryHit = sweepBillboardAxis(w, boundaryFeet, 0, 4.f);
    checkPhysics(boundaryHit && boundaryFeet.x <= residentEdge - BillboardMobHalfWidth + .001f,
                 "unloaded chunk boundary sweep");
    // Ceiling impacts are swept too; upward impulses cannot skip a thin roof.
    w.setBlock(10, 245, 0, Block::Stone);
    glm::vec3 ceilingFeet(10.5f, 241, .5f), ceilingVelocity(0, 60, 0);
    bool ceilingGrounded = false;
    moveBillboard(w, ceilingFeet, ceilingVelocity, {0, 0, 0}, .1f, false, ceilingGrounded);
    checkPhysics(ceilingFeet.y + BillboardMobHeight <= 245.001f &&
                 ceilingVelocity.y <= 0 && !billboardTouchesSolid(w, ceilingFeet), "ceiling sweep");
    w.setBlock(10, 245, 0, Block::Air);
    Animal cliffProbe;
    cliffProbe.type = billboardType(1);
    cliffProbe.position = {.5f, 245, .5f};
    checkPhysics(!canNavigateTo(cliffProbe, w, {1, 0}), "unsafe drop navigation");
    cliffProbe.position.y = 242;
    checkPhysics(canNavigateTo(cliffProbe, w, {1, 0}), "one-block descent navigation");
    // Exercise the full AI/physics integration for every identity descending a ledge.
    for (int z = -2; z <= 3; ++z) w.setBlock(0, 241, z, Block::Stone);
    Player descentObserver({20.5f, 241, .5f});
    descentObserver.setCreativeMode(true);
    for (std::size_t role = 0; role < BillboardMobCount; ++role) {
        Animal walker;
        walker.type = billboardType(role);
        walker.position = {.5f, 242, .5f};
        walker.heading = {1, 0};
        walker.grounded = true;
        walker.thinkTimer = 100;
        for (int tick = 0; tick < 180; ++tick)
            updateAnimal(walker, 1.f / 30, w, descentObserver, combatInventory, 0);
        checkPhysics(walker.position.x > 2 && walker.grounded &&
                     std::abs(walker.position.y - 241.f) < .001f &&
                     !billboardTouchesSolid(w, walker.position), "role descent " + std::to_string(role));
    }
    for (int z = -2; z <= 3; ++z) w.setBlock(0, 241, z, Block::Air);

    // A walking path over a full-block rise must become an actual jump rather
    // than a navigation heading that is canceled by collision each tick.
    for (int x = 0; x <= 22; ++x)
        for (int z = -2; z <= 2; ++z)
            w.setBlock(x, 247, z, Block::Stone);
    for (int x = 3; x <= 5; ++x)
        for (int z = -2; z <= 2; ++z)
            w.setBlock(x, 248, z, Block::Stone);
    Player stepTarget({20.5f, 248.01f, .5f});
    for (std::size_t role = 0; role < BillboardMobCount; ++role) {
        Animal walker;
        walker.type = billboardType(role);
        walker.position = {1.5f, 248.01f, .5f};
        walker.heading = {1, 0};
        walker.grounded = true;
        walker.memoryTimer = 12.0f;
        walker.rememberedTarget = stepTarget.position();
        animals_.push_back(walker);
        bool reachedStep = false;
        for (int tick = 0; tick < 150 && !reachedStep; ++tick) {
            updateAnimal(animals_.back(), .04f, w, stepTarget, combatInventory, 0);
            reachedStep = animals_.back().position.x > 3.4f &&
                          animals_.back().position.y >= 248.95f;
        }
        if (!reachedStep && firstFailure.empty())
            firstFailure = "one-block step for role " + std::to_string(role) +
                " at " + std::to_string(animals_.back().position.x) + "," +
                std::to_string(animals_.back().position.y);
        ok &= reachedStep;
        animals_.clear();
    }
    for (int z = -2; z <= 2; ++z) {
        w.setBlock(4, 249, z, Block::Stone);
        w.setBlock(5, 249, z, Block::Stone);
        w.setBlock(5, 250, z, Block::Stone);
    }
    for (std::size_t role = 0; role < BillboardMobCount; ++role) {
        Animal walker;
        walker.type = billboardType(role);
        walker.position = {1.5f, 248.01f, .5f};
        walker.heading = {1, 0};
        walker.grounded = true;
        walker.memoryTimer = 16.0f;
        walker.rememberedTarget = stepTarget.position();
        animals_.push_back(walker);
        bool climbedStairs = false;
        for (int tick = 0; tick < 250 && !climbedStairs; ++tick) {
            updateAnimal(animals_.back(), .04f, w, stepTarget, combatInventory, 0);
            if (animals_.back().position.y < 247.0f) {
                if (firstFailure.empty())
                    firstFailure = "stair fall for role " + std::to_string(role) +
                        " at " + std::to_string(animals_.back().position.x) + "," +
                        std::to_string(animals_.back().position.y) + "," +
                        std::to_string(animals_.back().position.z) +
                        " tick " + std::to_string(tick);
                break;
            }
            climbedStairs = animals_.back().position.x > 5.35f &&
                            animals_.back().position.y >= 250.95f;
        }
        if (!climbedStairs && firstFailure.empty())
            firstFailure = "stair climb for role " + std::to_string(role) +
                " at " + std::to_string(animals_.back().position.x) + "," +
                std::to_string(animals_.back().position.y) + "," +
                std::to_string(animals_.back().position.z);
        ok &= climbedStairs;
        animals_.clear();
    }
    for (int z = -2; z <= 2; ++z) {
        w.setBlock(4, 249, z, Block::Air);
        w.setBlock(5, 249, z, Block::Air);
        w.setBlock(5, 250, z, Block::Air);
    }
    // A roof one cell above the ledge lacks the 1.75-block headroom needed
    // for either a jump or a standable destination.
    for (int x = 1; x <= 5; ++x)
        for (int z = -1; z <= 1; ++z)
            w.setBlock(x, 250, z, Block::Stone);
    float blockedSurface = 0.0f;
    const bool lowRoofBlocked = !billboardFooting(
        w, {3.5f, .5f}, 248.01f, .08f, 1.02f, blockedSurface);
    for (int x = 1; x <= 5; ++x)
        for (int z = -1; z <= 1; ++z)
            w.setBlock(x, 250, z, Block::Air);
    for (int z = -2; z <= 2; ++z)
        w.setBlock(3, 249, z, Block::Stone);
    const bool tallWallBlocked = !billboardFooting(
        w, {3.5f, .5f}, 248.01f, .08f, 1.02f, blockedSurface);
    for (int z = -2; z <= 2; ++z)
        w.setBlock(3, 249, z, Block::Air);
    w.setBlock(3, 248, 0, Block::WoodenSlab);
    const bool slabPassable = billboardFooting(
        w, {3.5f, .5f}, 248.01f, .08f, 1.02f, blockedSurface) &&
        std::abs(blockedSurface - 248.5f) < .02f;
    w.setBlock(3, 248, 0, Block::Snow);
    const bool snowPassable = !billboardTouchesSolid(w, {3.5f, 248.01f, .5f}) &&
        billboardFooting(w, {3.5f, .5f}, 248.01f, -.05f, .05f, blockedSurface) &&
        std::abs(blockedSurface - 248.0f) < .02f;
    w.setBlock(3, 248, 0, Block::Stone);
    if (!(lowRoofBlocked && tallWallBlocked && slabPassable && snowPassable) &&
        firstFailure.empty()) firstFailure = "step clearance or partial-block navigation (roof " +
            std::to_string(lowRoofBlocked) + ", wall " + std::to_string(tallWallBlocked) +
            ", slab " + std::to_string(slabPassable) + ", snow " +
            std::to_string(snowPassable) + ")";
    ok &= lowRoofBlocked && tallWallBlocked && slabPassable && snowPassable;

    animals_.clear();
    drops_.clear();
    spawnedChunks_.clear();
    Inventory pickupInventory;
    pickupInventory.clear();
    Player pickupPlayer(testPlayer.position());
    spawnDrop(pickupPlayer.position() + glm::vec3(0.0f, 0.8f, 0.0f),
              Item::DiamondPickaxe,
              1,
              321,
              glm::vec3(0.0f),
              1.0f);
    update(0.2f, w, pickupPlayer, pickupInventory, 1.0f);
    ok &= pickupInventory.count(Item::DiamondPickaxe) == 0 && drops_.size() == 1 &&
          drops_.front().stack.durability == 321;
    if (!drops_.empty()) {
        drops_.front().age = 1.1f;
        drops_.front().position = pickupPlayer.position() + glm::vec3(0.0f, 0.8f, 0.0f);
        drops_.front().velocity = glm::vec3(0.0f);
    }
    update(0.0f, w, pickupPlayer, pickupInventory, 1.0f);
    ok &= pickupInventory.count(Item::DiamondPickaxe) == 1 &&
          pickupInventory.selectedStack().durability == 321;
    if (!ok && firstFailure.empty()) firstFailure = "item pickup";
    animals_.clear();
    Animal variant;
    variant.position = testPlayer.position() + glm::vec3(2.0f, 0.0f, 0.0f);
    for (std::size_t sprite = 0; sprite < BillboardMobCount; ++sprite) {
        variant.type = billboardType(sprite);
        animals_.push_back(variant);
    }
    const std::string variantPath = "voxel_billboard_variant_smoke.vxm";
    SurvivalWorld reloaded(seed_);
    ok &= save(variantPath, seed_) && reloaded.load(variantPath, seed_);
    const auto billboards = reloaded.renderBillboards();
    ok &= billboards.size() == BillboardMobCount;
    for (std::size_t sprite = 0; sprite < BillboardMobCount; ++sprite)
        ok &= reloaded.mobName(static_cast<int>(sprite)) == billboardMobName(sprite) &&
              reloaded.animals_[sprite].type == billboardType(sprite) &&
              billboards[sprite].variant == sprite;
    if (!ok && firstFailure.empty()) firstFailure = "named mob identity save/load";
    std::filesystem::remove(variantPath);
    const std::string previousVersionPath = "voxel_previous_billboard_smoke.vxm";
    ok &= SaveFile::write(previousVersionPath, std::ios::binary, [&](std::ofstream& output) {
        output.write(MobMagic, 8);
        const std::uint32_t count = 1, markers = 0;
        const std::uint8_t oldType = 6, oldVariant = 2;
        return wr(output, seed_) && wr(output, count) && wr(output, oldType) &&
               wr(output, variant.position) && wr(output, variant.health) &&
               wr(output, variant.age) && wr(output, markers) &&
               (output.write("VAR1", 4), static_cast<bool>(output)) &&
               wr(output, count) && wr(output, oldVariant);
    });
    SurvivalWorld previousVersion(seed_);
    ok &= previousVersion.load(previousVersionPath, seed_) &&
          previousVersion.mobName(0) == billboardMobName(2);
    if (!ok && firstFailure.empty()) firstFailure = "previous billboard save migration";
    std::filesystem::remove(previousVersionPath);
    const std::string legacyPath = "voxel_legacy_wolf_smoke.vxm";
    ok &= SaveFile::write(legacyPath, std::ios::binary, [&](std::ofstream& output) {
        output.write(MobMagic, 8);
        const std::uint32_t count = 1;
        const std::uint8_t retiredWolfId = 3;
        const float health = 12.0f, age = 0.0f;
        const std::uint32_t markers = 0;
        return wr(output, seed_) && wr(output, count) && wr(output, retiredWolfId) &&
               wr(output, variant.position) && wr(output, health) && wr(output, age) &&
               wr(output, markers);
    });
    SurvivalWorld legacy(seed_);
    ok &= legacy.load(legacyPath, seed_) && legacy.renderBillboards().empty() &&
          legacy.diagnostics(testPlayer.position()).passive == 0 &&
          legacy.diagnostics(testPlayer.position()).hostile == 0;
    if (!ok && firstFailure.empty()) firstFailure = "legacy wolf load";
    std::filesystem::remove(legacyPath);
    {
        Inventory gui;gui.add(Item::Stone,3);SurvivalWorld droppedWorld(seed_);
        Player guiPlayer(w.findSafeSpawnNear(0,0));guiPlayer.setCreativeMode(true);
        const auto stack=gui.takeGuiDrop({UiSlotKind::PlayerInventorySlot,0},false);
        droppedWorld.spawnDrop(guiPlayer.position()+glm::vec3(0,.8f,0),stack.item,stack.count,stack.durability);
        ok &= gui.selectedStack().count==2 && droppedWorld.drops_.size()==1 && droppedWorld.drops_[0].stack.count==1;
        droppedWorld.update(.1f,w,guiPlayer,gui,1.f);
        ok &= gui.count(Item::Stone)==3 && gui.selectedStack().count==3 && droppedWorld.drops_.empty();
        if(Persistence::enabled()) {
            const std::string path="gui-drop-inventory.vxi";Inventory reload;
            ok &= gui.save(path,seed_) && reload.load(path,seed_) && reload.count(Item::Stone)==3;
            std::filesystem::remove(path);
        }
        if(!ok && firstFailure.empty()) firstFailure="GUI drop/pickup/slot/save consistency";
        gui.clear();gui.add(Item::Shield,1,81);gui.equipFromSlot(0);
        const auto shield=gui.takeGuiDrop({UiSlotKind::EquipmentSlot,4},true);
        droppedWorld.spawnDrop(guiPlayer.position()+glm::vec3(0,.8f,0),shield.item,shield.count,shield.durability);
        ok &= gui.equipment(4).empty() && droppedWorld.drops_.size()==1 && droppedWorld.drops_[0].stack.durability==81;
        droppedWorld.update(.1f,w,guiPlayer,gui,1.f);
        ok &= gui.selectedStack().item==Item::Shield && gui.selectedStack().durability==81 && droppedWorld.drops_.empty();
        if(!ok && firstFailure.empty()) firstFailure="Equipment drop/pickup durability";
    }
    {
        Animal hazard;hazard.type=AnimalType::Cow;hazard.position=w.findSafeSpawnNear(4,0);
        const auto cell=glm::ivec3(glm::floor(hazard.position));
        const Block old=w.getBlock(cell.x,cell.y,cell.z);
        w.setBlock(cell.x,cell.y,cell.z,Block::Lava);
        updateAnimal(hazard,0,w,testPlayer,combatInventory,1.f);
        ok &= hazard.burning.remaining==5;
        w.setBlock(cell.x,cell.y,cell.z,Block::Air);
        for(int n=0;n<52;++n) updateAnimal(hazard,.1f,w,testPlayer,combatInventory,1.f);
        ok &= std::abs(hazard.health-5.f)<.001f && hazard.burning.remaining==0;
        w.setBlock(cell.x,cell.y,cell.z,Block::Lava);hazard.position=glm::vec3(cell)+glm::vec3(.5f,.01f,.5f);
        updateAnimal(hazard,0,w,testPlayer,combatInventory,1.f);
        w.setBlock(cell.x,cell.y,cell.z,Block::Water);updateAnimal(hazard,.02f,w,testPlayer,combatInventory,1.f);
        ok &= hazard.burning.remaining==0;
        w.setBlock(cell.x,cell.y,cell.z,old);
        if(!ok && firstFailure.empty()) firstFailure="mob burning/extinguishing";
    }
    // The combat lane's origin may be ocean for an arbitrary seed. Natural
    // spawning must retain biome exclusions; observe a real eligible land
    // spawn instead of requiring ocean monsters in this regression fixture.
    const glm::vec3 spawnObserver=w.findSurvivalSpawnNear(0,0);
    w.generate(4,spawnObserver);
    SurvivalWorld spawnProbe(seed_);
    const auto spawnWaitStart = std::chrono::steady_clock::now();
    while (w.loadedChunkCount() < 25 &&
           std::chrono::steady_clock::now() - spawnWaitStart < std::chrono::seconds(5)) {
        w.updateStreaming(spawnObserver, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    for (int attempt = 0; attempt < 20; ++attempt)
        spawnProbe.spawnNearbyAnimals(w, spawnObserver, 1.0f);
    for(const auto& a:spawnProbe.animals_) if(isBillboard(a.type)) {
        const auto pos=glm::ivec3(glm::floor(a.position));
        ok &= std::max(w.blockLightAt(pos.x,pos.y+1,pos.z),w.sunlightAt(pos.x,pos.y+1,pos.z))<=6;
    }
    ok &= spawnProbe.spawnAttemptsLastTick_ == NaturalSpawnCandidates;
    if (!ok && firstFailure.empty()) firstFailure = "daytime hostile spawn";
    spawnProbe.animals_.clear();
    std::uint8_t variantMask = 0;
    bool sawNightSpawn = false;
    for (int attempt = 0; attempt < 100 && variantMask != 15; ++attempt) {
        spawnProbe.spawnNearbyAnimals(w, spawnObserver, 0.0f);
        for (const Animal& spawned : spawnProbe.animals_)
            if (isBillboard(spawned.type)) {
                sawNightSpawn = true;
                variantMask |= static_cast<std::uint8_t>(1U << billboardIndex(spawned.type));
            }
        if (spawnProbe.animals_.size() >= HostileMobCap)
            spawnProbe.animals_.clear();
    }
    const bool boundedNightBatch = spawnProbe.spawnAttemptsLastTick_ ==
        NaturalSpawnCandidates + NightHostileBonusCandidates;
    std::mt19937 rateRandom(0x2600U);
    std::uniform_real_distribution<float> rateRoll(0.0f, 1.0f);
    int oldHostileAttempts = 0, newHostileAttempts = 0;
    for (int batch = 0; batch < 4096; ++batch)
        for (int candidate = 0;
             candidate < NaturalSpawnCandidates + NightHostileBonusCandidates; ++candidate) {
            const bool hostile = rateRoll(rateRandom) < HostileCandidateChance;
            if (candidate < NaturalSpawnCandidates)
                oldHostileAttempts += static_cast<int>(hostile);
            newHostileAttempts += static_cast<int>(hostile);
        }
    const float rateRatio = static_cast<float>(newHostileAttempts) /
                            static_cast<float>(oldHostileAttempts);
    ok &= sawNightSpawn && variantMask == 15 && boundedNightBatch &&
          rateRatio > 1.48f && rateRatio < 1.52f;
    if (!ok && firstFailure.empty()) firstFailure = "night spawn or sprite distribution (spawn=" +
        std::to_string(sawNightSpawn) + ", mask=" + std::to_string(variantMask) +
        ", rate=" + std::to_string(rateRatio) +
        ", x=" + std::to_string(testPlayer.position().x) +
        ", z=" + std::to_string(testPlayer.position().z) +
        ", chunks=" + std::to_string(w.loadedChunkCount()) + ")";
    animals_ = std::move(oldAnimals);
    drops_ = std::move(oldDrops);
    experienceOrbs_ = std::move(oldOrbs);
    arrows_ = std::move(oldArrows);
    explosionEffects_ = std::move(oldEffects);
    spawnedChunks_ = std::move(oldSpawned);
    report = ok ? std::to_string(terrainPhysicsCases) + " terrain physics regressions; mob combat, 1.75-block hitbox, one-block steps/stairs and headroom, light-gated spawning (hostile candidate rate " +
                  std::to_string(rateRatio) + "x), exact stacked arrow volleys, two archer sources, projectile immunity, fall damage, melee/explosion cooldowns, four named roles, old billboard/Wolf saves, GUI drop/pickup/save consistency, and Creative immunity passed"
                : "combat regression: " + firstFailure;
    return ok;
}

void SurvivalWorld::lightningDamage(const glm::vec3& center,World& world) {
    for(auto& animal:animals_) {
        if(animal.deathTimer>0 || animal.health<=0 || glm::distance(animal.position+glm::vec3(0,.8f,0),center)>3) continue;
        const glm::vec3 delta=animal.position+glm::vec3(0,.8f,0)-center;
        RayHit hit;
        if(glm::length(delta)>.01f && world.raycast(center+glm::vec3(0,.15f,0),glm::normalize(delta),glm::length(delta),hit)) continue;
        animal.health-=5; animal.hurtFlash=.25f;
        if(animal.health<=0) {
            if(!releaseDrops(animal,&world)){animal.health=1;continue;}
            animal.deathTimer=.65f; spawnExperience(animal.position,4);
            if(sounds_) sounds_->playMobDeath(mobSoundType(static_cast<std::uint8_t>(animal.type)),animal.position);
        }
    }
}

bool Inventory::replaceHeld(bool offhand,const ItemStack& expected,const ItemStack& replacement){
    auto& stack=offhand?equipment_[4]:slots_[selectedSlot_];
    if(stack.item!=expected.item||stack.count!=expected.count||stack.identity!=expected.identity)return false;
    stack=replacement;normalize(stack);return true;
}

void SurvivalWorld::vehicleObstacles(std::vector<RenderCuboid>& out,const glm::vec3& origin,float radius) const {
    out.clear();
    for(const auto& a:animals_)if(a.deathTimer<=0 && glm::distance(a.position,origin)<radius){
        const bool humanoid = a.type == AnimalType::Villager || a.type == AnimalType::Pillager;
        const bool billboard = isBillboard(a.type);
        const float half = humanoid ? HumanoidMobHalfWidth : billboard ? BillboardMobHalfWidth : .38f;
        const float height = humanoid ? HumanoidMobHeight : billboard ? BillboardMobHeight : 1.15f;
        out.push_back({a.position+glm::vec3(0,height*.5f,0),{half*2,height,half*2},{1,1,1},{}});
    }
}

bool SurvivalWorld::anyMobIntersects(const glm::vec3& minimum, const glm::vec3& maximum) const {
    for (const auto& a : animals_) {
        if (a.deathTimer > 0) continue;
        const bool humanoid = a.type == AnimalType::Villager || a.type == AnimalType::Pillager;
        const bool billboard = isBillboard(a.type);
        const float half = humanoid ? HumanoidMobHalfWidth : billboard ? BillboardMobHalfWidth : .38f;
        const float height = humanoid ? HumanoidMobHeight : billboard ? BillboardMobHeight : 1.15f;
        const glm::vec3 low = a.position - glm::vec3(half, 0, half);
        const glm::vec3 high = a.position + glm::vec3(half, height, half);
        if (low.x < maximum.x && high.x > minimum.x && low.y < maximum.y &&
            high.y > minimum.y && low.z < maximum.z && high.z > minimum.z) return true;
    }
    return false;
}
