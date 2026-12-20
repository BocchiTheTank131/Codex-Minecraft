#pragma once

#include "Block.h"
#include "Burning.h"
#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <unordered_set>
#include <unordered_map>
#include <vector>
#include <functional>

class Player;
struct UiHit;
class SoundSystem;
class World;
class Adventure;

// Never reorder existing values: inventory V4 saves store these numeric IDs.
enum class Item : std::uint16_t {
    None = 0,
    Grass,
    Dirt,
    Stone,
    Sand,
    Log,
    Leaves,
    Water,
    CoalOre,
    IronOre,
    GoldOre,
    CopperOre,
    DiamondOre,
    Planks,
    Stick,
    CraftingTable,
    Torch,
    WoodPickaxe,
    StonePickaxe,
    IronPickaxe,
    WoodAxe,
    StoneAxe,
    IronAxe,
    WoodShovel,
    StoneShovel,
    IronShovel,
    Seeds,
    Wheat,
    Bread,
    RawMeat,
    RawBeef,
    RawPork,
    Wool,
    CookedBeef,
    CookedPork,
    Cobblestone,
    StoneBricks,
    Bricks,
    Glass,
    Gravel,
    Clay,
    Snow,
    SnowBlock,
    BirchPlanks,
    BirchLog,
    BirchLeaves,
    Cactus,
    Furnace,
    Bookshelf,
    WoodenDoor,
    WoodenSlab,
    StoneSlab,
    Coal,
    IronIngot,
    GoldIngot,
    Diamond,
    CopperIngot,
    Apple,
    Leather,
    RawMutton,
    CookedMutton,
    Granite,
    Diorite,
    Andesite,
    MossyCobblestone,
    MossyStoneBricks,
    Ice,
    Mud,
    TallGrass,
    RedFlower,
    YellowFlower,
    Ladder,
    Chest,
    GoldPickaxe,
    GoldAxe,
    GoldShovel,
    DiamondPickaxe,
    DiamondAxe,
    DiamondShovel,
    WoodSword,
    StoneSword,
    IronSword,
    GoldSword,
    DiamondSword,
    Paper,
    Book,
    ClayBall,
    Brick,
    Snowball,
    Charcoal,
    SugarCane,
    Vine,
    CoalBlock,
    IronBlock,
    GoldBlock,
    CopperBlock,
    DiamondBlock,
    HayBale,
    Sandstone,
    PolishedGranite,
    PolishedDiorite,
    PolishedAndesite,
    LightningRod,
    // Appended IDs: existing worlds and inventory save IDs remain stable.
    SpruceLog, SprucePlanks, SpruceLeaves,
    JungleLog, JunglePlanks, JungleLeaves,
    AcaciaLog, AcaciaPlanks, AcaciaLeaves,
    DarkOakLog, DarkOakPlanks, DarkOakLeaves,
    Podzol, Mycelium, CoarseDirt,
    PackedIce, BlueIce, Terracotta,
    TerracottaRed, TerracottaOrange, TerracottaYellow,
    TerracottaWhite, TerracottaBrown, Bamboo,
    Fern, DeadBush, LilyPad,
    RedMushroom, BrownMushroom, MushroomStem,
    RedMushroomBlock, BrownMushroomBlock,
    // Generator V11: append only; historical save IDs are unchanged.
    Deepslate, DeepslateCoalOre, DeepslateIronOre, DeepslateCopperOre, DeepslateGoldOre, DeepslateDiamondOre, Bedrock, Lava,
    Cobweb, CrackedStoneBricks, SurveyorToken, CavernShard, AncientSeal,
    LeatherHelmet, LeatherChestplate, LeatherLeggings, LeatherBoots, GoldHelmet, GoldChestplate, GoldLeggings, GoldBoots, IronHelmet, IronChestplate, IronLeggings, IronBoots, DiamondHelmet, DiamondChestplate, DiamondLeggings, DiamondBoots, Shield,
    OakBoat, BirchBoat, SpruceBoat, JungleBoat, AcaciaBoat, DarkOakBoat, EmptyMap, FilledMap, Compass,
    // v2.15.0: append only, all historical save IDs retained.
    Carrot, Potato, BakedPotato, Beetroot, BeetrootSeeds, PumpkinSeeds, Pumpkin, MelonSeeds, Melon, MelonSlice, SweetBerries, WoodHoe, StoneHoe, IronHoe, GoldHoe, DiamondHoe, BoneMeal, Composter, Shears, Bucket, MilkBucket, Egg, RawChicken, CookedChicken, Feather, Bowl, Sugar, BeetrootSoup, MushroomStew, PumpkinPie, Cookie, VegetableStew,
    // v2.16.0: stable types; orientation and connections are properties.
    OakStairs, OakSlab, OakFence, OakFenceGate, OakTrapdoor, OakDoor, OakStrippedLog, OakButton, OakPressurePlate, OakTable, OakChair, OakBench, OakSign, OakShelf, BirchStairs, BirchSlab, BirchFence, BirchFenceGate, BirchTrapdoor, BirchDoor, BirchStrippedLog, BirchButton, BirchPressurePlate, BirchTable, BirchChair, BirchBench, BirchSign, BirchShelf, SpruceStairs, SpruceSlab, SpruceFence, SpruceFenceGate, SpruceTrapdoor, SpruceDoor, SpruceStrippedLog, SpruceButton, SprucePressurePlate, SpruceTable, SpruceChair, SpruceBench, SpruceSign, SpruceShelf, JungleStairs, JungleSlab, JungleFence, JungleFenceGate, JungleTrapdoor, JungleDoor, JungleStrippedLog, JungleButton, JunglePressurePlate, JungleTable, JungleChair, JungleBench, JungleSign, JungleShelf, AcaciaStairs, AcaciaSlab, AcaciaFence, AcaciaFenceGate, AcaciaTrapdoor, AcaciaDoor, AcaciaStrippedLog, AcaciaButton, AcaciaPressurePlate, AcaciaTable, AcaciaChair, AcaciaBench, AcaciaSign, AcaciaShelf, DarkOakStairs, DarkOakSlab, DarkOakFence, DarkOakFenceGate, DarkOakTrapdoor, DarkOakDoor, DarkOakStrippedLog, DarkOakButton, DarkOakPressurePlate, DarkOakTable, DarkOakChair, DarkOakBench, DarkOakSign, DarkOakShelf, CobblestoneStairs, CobblestoneSlab, CobblestoneWall, StoneStairs, StoneCutSlab, StoneWall, StoneBricksStairs, StoneBricksSlab, StoneBricksWall, MossyCobblestoneStairs, MossyCobblestoneSlab, MossyCobblestoneWall, MossyStoneBricksStairs, MossyStoneBricksSlab, MossyStoneBricksWall, BricksStairs, BricksSlab, BricksWall, SandstoneStairs, SandstoneSlab, SandstoneWall, DeepslateStairs, DeepslateSlab, DeepslateWall, PolishedGraniteStairs, PolishedGraniteSlab, PolishedGraniteWall, PolishedDioriteStairs, PolishedDioriteSlab, PolishedDioriteWall, PolishedAndesiteStairs, PolishedAndesiteSlab, PolishedAndesiteWall, ChiseledStoneBricks, SmoothStone, SmoothSandstone, CutSandstone, PolishedDeepslate, DeepslateBricks, CrackedDeepslateBricks, RoofShingles, GlassPane, RoseGlassPane, AmberGlassPane, SmokedGlassPane, Lantern, Chain, Candle, Campfire, Bed, Barrel, Painting, ItemFrame, FlowerPot, Carpet, DirtPath, StonePaving, Scaffold,
    // v2.17.0: append only; all signal and facing values are state properties.
    PowerWire, Lever, Repeater, AndGate, OrGate, NotGate, PowerLamp, Hopper, Piston, StickyPiston, DaylightSensor, Observer, CropSensor, AutoHarvester,
    SurveyorCompass, EchoLantern, AncientExplorerTool, ResonantCore,
    Count
};

struct ItemStack {
    Item item = Item::None;
    int count = 0;
    int durability = 0;
    std::uint32_t identity = 0;
    bool empty() const {
        return item == Item::None || count <= 0;
    }
    void clear() {
        item = Item::None;
        count = 0;
        durability = 0;
        identity = 0;
    }
};

enum class RecipeCategory : int { All, Building, Tools, Food, Misc, Count };
enum class IngredientGroup : std::uint8_t { None, Planks, Logs };
struct Ingredient {
    Item item = Item::None;
    IngredientGroup group = IngredientGroup::None;
    Ingredient() = default;
    Ingredient(Item value) : item(value) {}
    Ingredient(IngredientGroup value) : group(value) {}
    bool empty() const { return item == Item::None && group == IngredientGroup::None; }
    bool accepts(Item value) const {
        if (group == IngredientGroup::Planks)
            return value == Item::Planks || value == Item::BirchPlanks ||
                   value == Item::SprucePlanks || value == Item::JunglePlanks ||
                   value == Item::AcaciaPlanks || value == Item::DarkOakPlanks;
        if (group == IngredientGroup::Logs)
            return value == Item::Log || value == Item::BirchLog ||
                   value == Item::SpruceLog || value == Item::JungleLog ||
                   value == Item::AcaciaLog || value == Item::DarkOakLog;
        return item == value;
    }
};
struct RecipeInfo {
    int w = 0;
    int h = 0;
    std::array<Ingredient, 9> cells{};
    Item output = Item::None;
    int count = 0;
    bool table = false;
    bool allowMirror = false;
    bool shapeless = false;
    RecipeCategory category = RecipeCategory::Misc;
};
const std::vector<RecipeInfo>& craftingRecipes();

class Inventory {
    friend class Villages;
    friend class AdventureTest;
    friend class VillageTest;
    friend class EngineOptimizationTest;
public:
    static constexpr int HotbarSlots = 9, TotalSlots = 36, CraftSlots = 9;
    static constexpr int EquipmentSlots = 5, OffhandSlot = 4;
    Inventory();
    const ItemStack& equipment(int index) const;
    bool clickEquipment(int index, bool rightClick, bool shiftClick = false);
    bool equipFromSlot(int index);
    void swapOffhand();
    ItemStack takeEquipment(int index, bool entireStack = true);
    bool consumeOffhand(int count = 1);
    bool damageOffhandTool(int amount = 1);
    int armorPoints() const;
    bool takeEquipmentBreak() { const bool value=equipmentBroke_;equipmentBroke_=false;return value; }
    float mitigatePhysical(float damage, bool blockable, const glm::vec3& incoming,
                          const glm::vec3& facing, bool blocking, bool& blocked);
    static bool runEquipmentSelfTest(std::string& report);
    std::uint8_t craftedRelicTools=0; // session events, copied as values; journal owns persistence
    int selectedSlot() const {
        return selectedSlot_;
    }
    void selectSlot(int slot);
    void cycleSlot(int direction);
    bool pickBlock(Item item, bool creativeMode);
    Item selectedItem() const;
    const ItemStack& selectedStack() const;
    const ItemStack& slot(int index) const;
    const ItemStack& craftSlot(int index) const;
    const ItemStack& cursorStack() const {
        return cursor_;
    }
    int count(Item item) const;
    int add(Item item, int amount = 1, int durability = -1, std::uint32_t identity = 0);
    bool remove(Item item, int amount = 1);
    bool consumeSelected(int amount = 1);
    bool damageSelectedTool(int amount = 1);
    bool replaceHeld(bool offhand, const ItemStack& expected, const ItemStack& replacement);
    void clear();
    void setCreativeCursor(Item item);
    bool handleCreativeClick(
        double mouseX, double mouseY, int width, int height, bool rightClick, bool shiftClick = false,int page = 0);
    bool handleCreativeClick(const UiHit& hit,bool rightClick,bool shiftClick = false);
    ItemStack craftingOutput(bool tableMode) const;
    bool takeCraftingOutput(bool tableMode);
    int craftOutputToInventory(bool tableMode);
    bool recipeCraftable(int recipeIndex, bool tableMode) const;
    void sortPlayer(int limit=TotalSlots);
    static void sortStacks(ItemStack* stacks,int count);
    int transferContainer(ItemStack* stacks,int count,int action); // 0 quick, 1 deposit, 2 take
    bool hotbarLocked(int slot) const {return slot>=0 && slot<HotbarSlots && (hotbarLocks_&(1u<<slot));}
    void toggleHotbarLock(int slot){if(slot>=0 && slot<HotbarSlots)hotbarLocks_^=std::uint16_t(1u<<slot);}
    bool fillRecipe(int recipeIndex, bool tableMode, bool maximize);
    bool shiftIngredientToCrafting(int playerSlot, int recipeIndex, bool tableMode);
    bool gatherMatchingToCursor();
    bool handleInventoryClick(double mouseX,
                              double mouseY,
                              int width,
                              int height,
                              bool rightClick,
                              bool tableMode,
                              bool shiftClick = false);
    bool clickPlayerSlot(int index, bool rightClick);
    bool clickExternalSlot(ItemStack& stack, bool rightClick, bool outputOnly = false);
    bool moveExternalToInventory(ItemStack& stack);
    bool movePlayerToExternal(int index, ItemStack* stacks, int stackCount);
    ItemStack takeCursor(bool singleItem);
    ItemStack takeSelected(bool entireStack);
    ItemStack takeSlot(int index, bool entireStack);
    ItemStack takeGuiDrop(const UiHit& hit, bool entireStack);
    void returnCraftingItems();
    bool load(const std::string& path, std::uint32_t seed);
    bool save(const std::string& path, std::uint32_t seed) const;
    std::function<bool()> captureSave(const std::string& path,std::uint32_t seed) const;
    static int maxStack(Item item);
    static int maxDurability(Item item);
    static bool runCraftingSelfTest(std::string& report);

private:
    friend class AutomationTest;
    friend class QolTest;
    std::uint16_t hotbarLocks_=0;
    std::array<ItemStack, EquipmentSlots> equipment_{};
    mutable int cachedArmorPoints_ = -1;
    bool equipmentBroke_ = false;
    std::array<ItemStack, TotalSlots> slots_{};
    std::array<ItemStack, CraftSlots> crafting_{};
    ItemStack cursor_{};
    int selectedSlot_ = 0;
    static void normalize(ItemStack& stack);
    static bool canMerge(const ItemStack& a, const ItemStack& b);
    static void clickStack(ItemStack& slot, ItemStack& cursor, bool rightClick);
    bool findCraftingMatch(bool tableMode, ItemStack& output, std::vector<int>* consumed) const;
};

Block itemToBlock(Item item);
Item blockToItem(Block block);
const std::vector<Item>& creativeCatalog();
bool isTool(Item item);
bool isDurable(Item item);
bool hasMainHandUse(Item item);
int armorSlot(Item item);
int armorDefense(Item item);
bool isSword(Item item);
bool canHarvestBlock(Item item, Block block);
Item smeltingResult(Item item);
bool isFood(Item item);
float foodValue(Item item);
static_assert(int(Item::Count)<=65535, "Item sentinel must fit the save byte");
float blockHardness(Block block);
float toolBreakMultiplier(Item item, Block block);
float attackDamage(Item item);
float attackCooldown(Item item);
glm::vec3 itemColor(Item item);

struct RenderItemSprite {
    glm::vec3 center{0};
    Item item = Item::None;
    float size = .42f;
    bool fixed=false;glm::vec3 normal{0,0,1};int rotation=0;
    bool worldPlant=false; // Potted plants use crossed world-atlas faces, not item icons.
};
struct RenderCuboid {
    glm::vec3 center{0};
    glm::vec3 size{1};
    glm::vec3 color{1};
    glm::vec3 direction{0};
    float yaw=0;
    int woodTexture=-1;
    bool instanced=false;
};
struct RenderBillboard {
    glm::vec3 feet{0};
    std::uint8_t variant = 0;
    float hurt = 0;
    float opacity = 1;
};
inline constexpr float BillboardMobHeight = 1.75f;
inline constexpr float BillboardMobHalfWidth = 0.355f;
inline constexpr float HumanoidMobHeight = 1.60f;
inline constexpr float HumanoidMobHalfWidth = .30f;
struct MobTarget {
    int index = -1;
    float distance = 0;
    glm::vec3 center{0};
    bool valid() const {
        return index >= 0;
    }
};
struct AttackResult {
    bool hit = false, killed = false, critical = false;
    float damage = 0;
    glm::vec3 position{0};
};

class Weather;
class SurvivalWorld {
    friend class VillageTest;
    friend class AdventureTest;
    friend class EngineOptimizationTest;
    friend class AutomationTest;
    friend class FarmingTest;
    friend class BuildingTest;
    friend class StabilityTest;
public:
    struct MobDiagnostics {
        int passive = 0;
        int hostile = 0;
        int passiveCap = 0;
        int hostileCap = 0;
        int spawnAttempts = 0;
        int spawnSuccesses = 0;
        int navigationQueries = 0;
        float aiMilliseconds = 0.0f;
        int arrows = 0;
    };
    explicit SurvivalWorld(std::uint32_t seed);
    void setSoundSystem(SoundSystem* sounds) { sounds_ = sounds; }
    void setWeather(const Weather* weather) { weather_ = weather; }
    void lightningDamage(const glm::vec3& center, World& world);
    void
    update(float deltaTime, World& world, Player& player, Inventory& inventory, float daylight);
    bool anyMobIntersects(const glm::vec3& minimum,const glm::vec3& maximum) const;
    bool spawnDrop(const glm::vec3& position,
                   Item item,
                   int amount = 1,
                   int durability = -1,
                   const glm::vec3& velocity = glm::vec3(0.4f, 0.8f, 0.2f),
                   float pickupDelay = 0.0f, std::uint32_t identity = 0);
    void spawnExperience(const glm::vec3& position, int amount);
    void spawnStructureMob(const glm::ivec3& position, bool hostile);
    bool spawnRelicAmbush(std::uint64_t,const std::array<glm::ivec3,2>&,const World&);
    bool relicEncounterAlive(std::uint64_t) const;
    bool relicEncountersValid(const Adventure&) const;
    bool isVillager(int)const;
    std::uint32_t talkingVillager=0;
    std::uint32_t villagerIdentity(int index,World&);
    bool villagerAvailable(std::uint32_t,glm::vec3,float distance=7)const;
    bool villageCheckpoint(World&,bool restore=false);
    void spawnBillboardPreview(const glm::vec3& origin, const glm::vec3& forward);
    bool summonMob(const std::string& name, const glm::vec3& position);
    void mapReferences(std::unordered_set<std::uint32_t>& references) const;
    bool feedAnimal(const glm::vec3& origin, const glm::vec3& direction, Item food, const World* world=nullptr);
    bool tendAnimal(int index, Inventory&, bool offhand, bool creative);
    // The caller already traced terrain along the same ray. A block wins a tie.
    MobTarget raycastMobBeforeBlock(const glm::vec3& origin, const glm::vec3& direction,
                                    float reach, float blockDistance) const;
    MobTarget raycastMob(const glm::vec3& origin,
                         const glm::vec3& direction,
                         float reach,
                         const World& world,
                         float blockDistance) const;
    AttackResult
    attackMob(int index, Item heldItem, bool critical, const glm::vec3& attackerPosition,World* recoveryWorld=nullptr);
    RenderCuboid mobOutline(int index) const;
    std::vector<RenderCuboid> renderCuboids() const;
    std::vector<RenderBillboard> renderBillboards() const;
    void renderCuboids(std::vector<RenderCuboid>& out) const;
    void renderCuboids(std::vector<RenderCuboid>& out,const glm::vec3& camera,float distance) const;
    void renderBillboards(std::vector<RenderBillboard>& out) const;
    void vehicleObstacles(std::vector<RenderCuboid>& out,const glm::vec3& origin,float radius) const;
    std::string mobName(int index) const;
    std::vector<RenderItemSprite> renderItemSprites() const;
    void renderItemSprites(std::vector<RenderItemSprite>& out) const;
    void renderItemSprites(std::vector<RenderItemSprite>& out,const glm::vec3& camera,float distance) const;
    std::vector<glm::vec3> takeExplosionEffects();
    void burningPositions(std::vector<glm::vec3>& positions) const;
    bool save(const std::string& path, std::uint32_t seed) const;
    std::function<bool()> captureSave(const std::string& path,std::uint32_t seed) const;
    bool load(const std::string& path, std::uint32_t seed);
    bool runCombatSelfTest(World& world, Player& player, Inventory& inventory, std::string& report);
    MobDiagnostics diagnostics(const glm::vec3& playerPosition) const;

private:
    // ID 3 is a retired Wolf ID in old save files. Never reuse it.
    enum class AnimalType : std::uint8_t { Cow = 0, Pig = 1, Sheep = 2, Villager = 4,
                                            Pillager = 5, BillboardFirst = 6, Chicken = 10 };
    static bool isBillboard(AnimalType type);
    static std::size_t billboardIndex(AnimalType type);
    static AnimalType billboardType(std::size_t index);
    struct Animal {
        std::uint64_t relicEncounter=0;
        std::uint32_t villagerId=0;
        Burning burning;
        AnimalType type = AnimalType::Cow;
        glm::vec3 position{0}, velocity{0}, home{0};
        glm::vec2 heading{1, 0};
        float thinkTimer = 0, attackCooldown = 0, hurtCooldown = 0, hurtFlash = 0, loveTimer = 0,
              breedingCooldown = 0, age = 0, health = 10, deathTimer = 0;
        float simulationAccumulator = 0;
        float ambientSoundTimer = 3.0f;
        float stepSoundTimer = 0.0f;
        float fuseTimer = 0.0f;
        float lungeCooldown = 0.0f;
        float stepJumpCooldown = 0.0f;
        float fleeTimer = 0, angerTimer = 0, memoryTimer = 0, idleTimer = 0,
              wanderPhase = 0;
        glm::vec3 rememberedTarget{0};
        // Pillager tactics are transient, like attackCooldown and heading.
        glm::vec2 attackFacing{1, 0}, detourWaypoint{0};
        float attackWindup = 0, detourTimer = 0;
        std::uint32_t attackTargetRevision = 0;
        bool sheared = false;
        float resourceTimer = 0, woolTimer = 0, gait = 0;
        // Presentation only: reconstructed from live state, never serialized.
        float modelYaw=0, modelMotion=0, modelClock=0;
        unsigned villageJob=3, villageRoutine=0;
        bool villageTalking=false, villageWorking=false;
        bool persistent = false;
        bool grounded = false, dropsReleased = false;
    };
    struct Drop {
        glm::vec3 position{0}, velocity{0};
        ItemStack stack{};
        float age = 0;
        float pickupDelay = 0;
        float simulationAccumulator = 0;
    };
    struct ExperienceOrb {
        glm::vec3 position{0}, velocity{0};
        int value = 1;
        float age = 0;
        float simulationAccumulator = 0;
    };
    struct Arrow {
        glm::vec3 position{0}, velocity{0};
        float age = 0.0f;
        bool active = true;
        std::uint8_t sourceType = 0;
    };
    std::uint32_t seed_ = 0;
    SoundSystem* sounds_ = nullptr;
    const Weather* weather_ = nullptr;
    std::vector<Animal> animals_;
    mutable std::unordered_map<std::uint32_t,std::size_t> villagerIndex_;
    std::vector<Drop> drops_;
    std::vector<ExperienceOrb> experienceOrbs_;
    std::vector<Arrow> arrows_;
    std::vector<glm::vec3> explosionEffects_;
    std::unordered_set<std::int64_t> spawnedChunks_;
    std::unordered_set<std::uint64_t> spawnedStructureMarkers_;
    float spawnAccumulator_ = 0.0f;
    float passiveSpawnCooldown_ = 0.0f;
    std::uint32_t spawnSequence_ = 0;
    int spawnAttemptsLastTick_ = 0;
    int spawnSuccessesLastTick_ = 0;
    int navigationQueriesLastTick_ = 0;
    float aiMilliseconds_ = 0.0f;
    glm::vec3 lastActivePlayerPosition_{0.0f};
    bool hasActivePlayerPosition_ = false;
    unsigned villageNavigationBudget_=0,villageNodesLastTick_=0,villageQueriesLastTick_=0;
    unsigned pillagerNavigationBudget_ = 0;
    glm::vec2 villageHeading(Animal&,World&,glm::vec3);
    bool villageFooting(const World&,glm::vec2,float,float,float,float&)const;
    void moveVillager(Animal&,World&,glm::vec3,float,glm::vec3&);
    void spawnNearbyAnimals(World& world, const glm::vec3& playerPosition, float daylight);
    void
    updateAnimal(Animal& animal, float deltaTime, World& world, Player& player,
                 const Inventory& inventory, float daylight);
    bool canNavigateTo(const Animal& animal, const World& world,
                       const glm::vec2& direction) const;
    glm::vec2 chooseNavigationHeading(Animal& animal, World& world,
                                      const glm::vec2& desired);
    bool pillagerFooting(const World&, glm::vec2, float height, float low, float high, float& surface) const;
    glm::vec2 pillagerHeading(Animal&, const World&, const glm::vec3& goal);
    void updatePillagerTactics(Animal&, float dt, const World&, Player&);
    void movePillager(Animal&, World&, glm::vec3 move, float dt, glm::vec3& next);
    static void appendPillagerModel(std::vector<RenderCuboid>&, const Animal&, float scale);
    bool canSeePlayer(const Animal& animal, const World& world,
                      const Player& player, float maximumDistance = 16.0f) const;
    void detonate(const glm::vec3& center, World& world, Player& player);
    void updateArrows(float deltaTime, World& world, Player& player);
    MobTarget targetedAnimal(const glm::vec3& origin, const glm::vec3& direction, float reach) const;
    bool releaseDrops(Animal& animal,World* recoveryWorld=nullptr);
    static std::int64_t chunkKey(int x, int z);
};
