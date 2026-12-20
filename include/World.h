#pragma once

#include "Block.h"
#include "GeneratorVersion.h"
#include "Adventure.h"
#include "Villages.h"
#include "CompactBlocks.h"
#include "Building.h"
#include "Automation.h"
#include "Biome.h"
#include "Noise.h"
#include "Structure.h"
#include "UndergroundStructures.h"
#include "CanyonCarver.h"
#include "Survival.h"
#include "ChunkStreaming.h"
#include "TerrainVertex.h"
#include "TerrainExploration.h"

#include <glad/glad.h>
#include <glm/glm.hpp>

#include <atomic>
#include <climits>
#include <array>
#include <condition_variable>
#include <chrono>
#include <cstdint>
#include <deque>
#include <exception>
#include <memory>
#include <optional>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

constexpr int CHUNK_SIZE = 16;
constexpr int WORLD_HEIGHT = 256;
constexpr int SEA_LEVEL = 48;

struct RayHit {
    glm::ivec3 block{0};
    glm::ivec3 adjacent{0};
    glm::ivec3 normal{0};
    float distance = 0.0f;
};

struct WorldGenerationDebug {
    float continentalness = 0.0f;
    float erosion = 0.0f;
    float temperature = 0.0f;
    float humidity = 0.0f;
    float weirdness = 0.0f;
    float peakValley = 0.0f;
    float river = 0.0f;
    int terrainHeight = 0;
    std::string biome;
    float caveCheese = 0.0f;
    float caveSpaghetti = 0.0f;
    float caveNoodle = 0.0f;
    int canyonRegionX = 0;
    int canyonRegionZ = 0;
    bool canyonActive = false;
    bool canyonSurfaceExposure = false;
    bool caveEntranceCandidate = false;
    float caveEntranceInfluence = 0.0f;
    int depthBelowSurface = 0;
    int aquiferLevel = 0;
    float effectiveTemperature = .5f;
    float surfaceTemperature = .5f;
    ClimateRegion climate = ClimateRegion::Temperate;
};

struct WorldgenSurvey {
    int surfaceColumns = 0;
    int exposedColumns = 0;
    int entranceCandidates = 0;
    int openEntrances = 0;
    int entranceOpeningColumns = 0;
    int broadEntrances = 0;
    int dryCaveBlocks = 0;
    int floodedCaveBlocks = 0;
    int maximumBorderRise = 0;
    bool deterministic = true;
};

// Tile ID and RGB tint share the previous four-byte material slot. Tile 255
// retains the custom-model UV sentinel; ordinary tiles fit in the low byte.
struct VoxelMaterial {
    std::uint32_t packed;
    VoxelMaterial(float tile = -1.0f)
        : packed(0xffffff00U | (tile < 0 ? 255U : static_cast<std::uint32_t>(tile))) {}
    operator float() const { return (packed & 255U) == 255U ? -1.0f : float(packed & 255U); }
    void setTint(std::uint32_t rgb) { packed = (packed & 255U) | (rgb << 8U); }
};
struct VoxelVertex {
    glm::vec3 position;
    glm::vec2 uv;
    glm::vec3 normal;
    float sunLight = 1.0f;
    float blockLight = 0.0f;
    float ao = 1.0f;
    VoxelMaterial atlasTile;
};
static_assert(sizeof(VoxelVertex) == 48, "Climate tint must not enlarge terrain vertices");

struct BlockEntityPosition {
    int x = 0;
    int y = 0;
    int z = 0;
    bool operator==(const BlockEntityPosition& other) const {
        return x == other.x && y == other.y && z == other.z;
    }
};

struct BlockEntityPositionHash {
    std::size_t operator()(const BlockEntityPosition& position) const;
};

struct FurnaceData {
    ItemStack input{};
    ItemStack fuel{};
    ItemStack output{};
    float fuelRemaining = 0.0f;
    float fuelCapacity = 0.0f;
    float progress = 0.0f;
    Item progressInput=Item::None;
};

struct ChestData {
    std::array<ItemStack, 27> slots{};
};

struct BuildingText { std::string text; };

struct MeshBounds {
    glm::vec3 minimum{0};
    glm::vec3 maximum{0};
    bool valid = false;
};

// Main/render-thread owned. Chunks hold a reference until their range is freed.
// Ranges use vertex units so glMultiDrawArrays needs no byte conversions.
class TerrainBufferPage {
public:
    struct Range { std::size_t first, count; };
    explicit TerrainBufferPage(std::size_t vertices,unsigned indexBytes=0);
    ~TerrainBufferPage();
    TerrainBufferPage(const TerrainBufferPage&) = delete;
    TerrainBufferPage& operator=(const TerrainBufferPage&) = delete;
    bool allocate(std::size_t count, std::size_t& first);
    void release(std::size_t first, std::size_t count) noexcept;

    GLuint vao = 0;
    GLuint vbo = 0,ebo=0;
    unsigned indexBytes=0;
    std::size_t byteStride() const {return sizeof(PackedTerrainVertex)+2*indexBytes;}
    std::uint64_t drawStamp=0;
    std::size_t capacity = 0;
    std::size_t allocated = 0;
    std::size_t allocationCount = 0;
    std::vector<Range> freeRanges;
    mutable std::vector<GLint> drawFirst;
    mutable std::vector<GLsizei> drawCount;
    mutable std::vector<const void*> drawOffsets;
    mutable std::vector<GLint> drawBase;
};

class Chunk {
public:
    Chunk(int chunkX, int chunkZ, std::vector<Block> data = {}, int minimumY = 0, int maximumY = WORLD_HEIGHT);
    ~Chunk();

    Chunk(const Chunk&) = delete;
    Chunk& operator=(const Chunk&) = delete;

    int x = 0;
    int z = 0;
    int minimumY = 0;
    int maximumY = WORLD_HEIGHT;
    int allocatedMaximumY() const { return minimumY + static_cast<int>(blocks.size() / (CHUNK_SIZE * CHUNK_SIZE)); }
    std::size_t indexAt(int localX, int y, int localZ) const {
        return static_cast<std::size_t>(((y - minimumY) * CHUNK_SIZE + localZ) * CHUNK_SIZE + localX);
    }
    void ensureHeight(int y);
    CompactBlocks blocks;
    std::vector<std::uint8_t> packedLight;
    std::vector<std::uint32_t> buildingCells,signCells,displayCells,automationCells;
    // Sorted local indices, owned by the chunk. Bulk block replacement must
    // rebuild this index; ordinary mutations go through setLocal.
    mutable bool climateColorsReady = false;
    mutable std::array<std::array<glm::vec3,4>,3> climateColors{};
    std::vector<std::uint32_t> lightEmitters;
    std::vector<std::uint32_t> farmCells;
    void rebuildLightEmitterIndex();
    int requestedLod=0,meshLod=0;
    int highestRenderableY = -1;
    std::array<std::int16_t, CHUNK_SIZE * CHUNK_SIZE> precipitationTop{};
    std::shared_ptr<TerrainBufferPage> opaquePage;
    std::shared_ptr<TerrainBufferPage> waterPage;
    std::size_t waterFirstVertex=0;
    GLsizei opaqueUniqueVertices=0,waterUniqueVertices=0;
    std::size_t opaqueFirstVertex = 0;
    GLsizei opaqueVertexCount = 0;
    std::size_t opaqueBufferCapacity = 0;
    GLuint waterVao = 0;
    GLuint waterVbo = 0;
    GLsizei waterVertexCount = 0;
    std::size_t waterBufferCapacity = 0;
    MeshBounds opaqueBounds;
    MeshBounds waterBounds;
    std::uint64_t meshRevision = 0;
    std::uint64_t meshIdentity = 0;
    std::shared_ptr<std::atomic<std::uint64_t>> meshRevisionToken =
        std::make_shared<std::atomic<std::uint64_t>>(0);

    Block getLocal(int localX, int y, int localZ) const;
    void setLocal(int localX, int y, int localZ, Block block);
    std::uint8_t sunlightLocal(std::size_t index) const {
        return index < packedLight.size() ? static_cast<std::uint8_t>(packedLight[index] >> 4U) : 15;
    }
    std::uint8_t blockLightLocal(std::size_t index) const {
        return index < packedLight.size() ? static_cast<std::uint8_t>(packedLight[index] & 0x0fU) : 0;
    }
    void setSunlightLocal(std::size_t index, std::uint8_t value) {
        packedLight[index] = static_cast<std::uint8_t>(
            (packedLight[index] & 0x0fU) | ((value & 0x0fU) << 4U));
    }
    void setBlockLightLocal(std::size_t index, std::uint8_t value) {
        packedLight[index] = static_cast<std::uint8_t>(
            (packedLight[index] & 0xf0U) | (value & 0x0fU));
    }
};

class World {
    friend class AdventureTest;
    friend class VillageTest;
    friend class EngineOptimizationTest;
    friend class Automation;
    friend class AutomationTest;
    friend class IconTest;
    friend class BuildingTest;
public:
    struct VisibleChunks {
        std::vector<const Chunk*> opaque;
        std::vector<const Chunk*> water;
        std::size_t traversed = 0;
        std::size_t distanceAccepted = 0;
        std::size_t legacyVisible = 0;
    };
    explicit World(std::uint32_t seed = 2026, std::uint32_t generationVersion = LatestGeneratorVersion);
    ~World();

    std::array<glm::vec3,6> optimizationScenes() const;
    std::uint64_t visibilityIdentity() const {return visibilityIdentity_;}
    std::uint64_t visibilityRevision() const {return visibilityRevision_;}
    void generate(int renderDistance, const glm::vec3& initialPosition = glm::vec3(0.0f));
    bool loadWorld(const std::string& path, glm::vec3& playerPosition);
    bool saveWorld(const std::string& path, const glm::vec3& playerPosition) const;
    std::function<bool()> captureSaveWorld(const std::string& path,const glm::vec3& playerPosition) const;
    std::uint32_t seed() const {
        return seed_;
    }
    void updateStreaming(const glm::vec3& playerPosition, int meshBudget = 2);
    void setStreamingQuality(ChunkStreamingQuality quality);
    void setTerrainLod(int strength);
    void setTerrainMemoryBudget(int preset);
    std::size_t terrainMemoryTarget() const {return (terrainMemoryBudget_==1?512ULL:terrainMemoryBudget_==3?4096ULL:2048ULL)*1024ULL*1024ULL;}
    void setStreamingView(const glm::vec3& direction, float frameMilliseconds);
    ChunkStreamingDiagnostics streamingDiagnostics() const;
    Automation automation;
    void revalidateSupports(glm::ivec3);
    bool automationBatch(const std::vector<std::pair<glm::ivec3,Block>>& expected,const std::vector<std::pair<glm::ivec3,Block>>& replacement);
    void updateFluids(float deltaTime, int updateBudget = 96);
    void updateBlockEntities(float deltaTime);
    std::vector<StructureMobMarker> takeActiveStructureMobMarkers(bool spawnAllowed = true);
    void drawOpaque(const glm::mat4& viewProjection) const;
    void drawWater(const glm::mat4& viewProjection, const glm::vec3& cameraPosition) const;
    const VisibleChunks& collectVisibleChunks(const glm::mat4& viewProjection,
                                             const glm::vec3& cameraPosition) const;
    void drawOpaque(const VisibleChunks& visible) const;
    void drawWater(const VisibleChunks& visible) const;

    Block getBlock(int x, int y, int z) const;
    void setBlock(int x, int y, int z, Block block);
    void activeFarmCells(std::vector<glm::ivec3>& output) const;
    std::uint64_t farmResidencyAt(int x,int z) const;
    bool hasLoadedChunkAt(int x, int z) const;
    float precipitationHeight(int x, int z) const;
    bool canPlacePlant(const glm::ivec3& position, Block block) const;
    int fillBlocks(const glm::ivec3& low, const glm::ivec3& high, Block block);
    bool isSolidAt(int x, int y, int z) const;
    std::uint8_t sunlightAt(int x, int y, int z) const;
    std::uint8_t blockLightAt(int x, int y, int z) const;
    bool hasBlockNear(const glm::vec3& position, Block block, float radius) const;
    bool hasClimbableNear(const glm::vec3& position, float radius) const;
    FurnaceData* furnaceAt(const glm::ivec3& position, bool create = false);
    const auto& buildingTexts() const {return buildingTexts_;}
    bool setBuildingText(const glm::ivec3&,const std::string&);
    std::string buildingText(const glm::ivec3&) const;
    void refreshBuildingConnections(int chunkX,int chunkZ);
    void flushBuildingDrops(SurvivalWorld&);
    bool retainBuildingDrop(const glm::vec3& position,const ItemStack& stack);
    bool retainBuildingDrops(const glm::vec3& position,const std::vector<ItemStack>& stacks);
    std::vector<ItemStack> blockEntityContents(const glm::ivec3& position) const;
    void nearbyBuildingSigns(const glm::vec3&,std::vector<glm::ivec3>&) const;
    void renderBuildingItems(std::vector<RenderItemSprite>&,const glm::vec3&) const;
    ChestData* chestAt(const glm::ivec3& position, bool create = false);
    std::vector<ItemStack> takeBlockEntityContents(const glm::ivec3& position);
    int terrainHeight(int worldX, int worldZ) const;
    std::optional<glm::vec3> findBedSpawn(const glm::ivec3&,bool generateMissing=true) const;
    glm::vec3 findSafeSpawnNear(int worldX, int worldZ) const;
    glm::vec3 findSurvivalSpawnNear(int worldX, int worldZ) const;
    bool runDiversityAudit(const std::string& directory, std::string& report, bool spawnOnly=false) const;
    bool runExpansionAudit(const std::string& directory, std::string& report,
                           const std::string& mode="validate") const;
    void prepareSpawnTerrain(const glm::vec3& position);
    bool runUndergroundAudit(const std::string& directory,std::string& report) const;
    bool runBiomeAudit(const std::string& directory, std::string& report) const;
    bool runDensityAudit(const std::string& directory, std::string& report, unsigned modernVersion = 11) const;
    bool runAestheticsAudit(const std::string& directory,std::string& report,unsigned modernVersion=18) const;
    bool runExplorationAudit(const std::string& directory,std::string& report,unsigned modernVersion=12) const;
    bool runStreamingSelfTest(std::string& report);
    bool runOptimizationSelfTest(std::string& report);
    void writeOptimizationChunkHashes(const std::string& path) const;
    void setWaterBatchingForValidation(bool enabled) {waterBatching_=enabled;}
    bool runGeographyAudit(const std::string& directory, std::string& report) const;
    bool runPatch272SelfTest(std::string& report) const;
    BiomeClimate biomeClimateAt(int worldX, int worldZ, float elevation = std::numeric_limits<float>::quiet_NaN()) const;
    std::string biomeNameAt(int worldX, int worldZ) const;
    WorldGenerationDebug generationDebugAt(int worldX, int worldZ,
                                           int worldY = SEA_LEVEL,
                                           bool detailed = false) const;
    Adventure adventure;
    bool villageSiteUnmodified(glm::ivec3) const;
    Villages villages;
    float villageTime=100.f;
    std::shared_ptr<const StructurePlan> cachedVillageNear(glm::ivec3) const;
    std::shared_ptr<const UndergroundPlan> cachedUndergroundPlan(int rx,int rz) const;
    std::vector<AdventureDiscovery> nearbyAdventureSites(glm::vec3,float) const;
    int generationVersion() const { return generationVersion_; }
    int minimumY() const { return generationVersion_ >= 11 ? -64 : 0; }
    int maximumY() const { return generationVersion_ >= 11 ? 320 : WORLD_HEIGHT; }
    int heightSpan() const { return maximumY() - minimumY(); }
    int seaLevel() const { return generationVersion_ >= 11 ? 64 : SEA_LEVEL; }

    bool raycast(const glm::vec3& origin,
                 const glm::vec3& direction,
                 float maxDistance,
                 RayHit& hit) const;
    bool collisionReady(const glm::vec3& minimum,const glm::vec3& maximum) const;
    void mapReferences(std::unordered_set<std::uint32_t>& references) const;
    bool aabbIntersectsSolid(const glm::vec3& minimum, const glm::vec3& maximum) const;
    bool blockIntersectsAabb(const glm::ivec3& block,
                             const glm::vec3& minimum,
                             const glm::vec3& maximum) const;
    BuildingBoxes blockBoxes(const glm::ivec3& block,bool collision=false) const;
    bool blockCollisionBounds(const glm::ivec3& block,
                              glm::vec3& minimum,
                              glm::vec3& maximum) const;
    bool aabbTouchesBlock(const glm::vec3& minimum,
                          const glm::vec3& maximum,
                          Block block,
                          float tolerance = 0.02f) const;
    bool simulationActiveAt(float worldX, float worldZ) const;

    int loadedChunkCount() const {
        return static_cast<int>(chunks_.size());
    }
    int pendingChunkCount() const;
    int queuedMeshRebuildCount() const {
        return static_cast<int>(dirtySet_.size());
    }
    int pendingCpuMeshCount() const;
    int completedMeshCount() const;
    std::size_t renderedTriangleCount() const {return renderedTriangleCount_;}
    std::size_t renderedVertexCount() const {return renderedVertexCount_;}
    const std::array<std::size_t,4>& renderedLodCounts() const {return renderedLodCounts_;}
    std::size_t frustumCulledCount() const {return frustumCulledCount_;}
    int waterSubmissionCount() const {return waterSubmissionCount_;}
    int renderedChunkCount() const { return renderedChunkCount_; }
    struct TerrainMemory {
        std::size_t vertices=0,uniqueVertices=0,indexCount=0,usedBytes=0,capacityBytes=0;
        std::size_t reservedBytes=0,freeBytes=0,largestFreeBytes=0,retiredBytes=0,budgetBytes=0,pages=0;
        std::size_t vertexBytes=0,indexBytes=0,vertexCapacityBytes=0,indexCapacityBytes=0;
    };
    TerrainMemory terrainMemory() const;
    int opaqueSubmissionCount() const { return opaqueSubmissionCount_; }
    float lastChunkRebuildMilliseconds() const { return lastChunkRebuildMilliseconds_; }
    float lastMeshUploadMilliseconds() const { return lastMeshUploadMilliseconds_; }
    std::size_t uploadedVertexCount() const { return uploadedVertexCount_; }
    float lastBlockEditMilliseconds() const { return lastBlockEditMilliseconds_; }
    bool runMeshEditSmokeTest(std::string& report);
    bool runAsyncMeshSmokeTest(std::string& report);
    bool runFluidSmokeTest(std::string& report);
    bool runHabitatSmokeTest(std::string& report);
    bool runGenerationSmokeTest(std::string& report) const;
    bool runCraftingContentSmokeTest(std::string& report);
    bool runEquipmentWorldSelfTest(std::string& report);
    WorldgenSurvey runWorldgenSurvey() const;
    bool runStructureGenerationSmokeTest(std::string& report,
                                         glm::ivec3* representativeChest = nullptr,
                                         int regionRadius = 4) const;
    int renderDistance() const {
        return renderDistance_;
    }
    void setRenderDistance(int value);
    void setSimulationDistance(int value);
    int simulationDistance() const { return simulationDistance_; }

private:
    bool automationMoving_=false;
    glm::vec3 findCollisionSpawnNear(int worldX,int worldZ) const;
    mutable std::optional<glm::ivec2> survivalSpawnRegion_;
    bool nativeCavityAt(int x,int y,int z) const;
    std::vector<TerrainExploration::CaveEntrance> diversityEntrances(int cx,int cz) const;
    struct TerrainSample {
        int height = SEA_LEVEL;
        Biome biome = Biome::Plains;
        float continentalness = 0.0f;
        float naturalContinentalness = 0.0f;
        float erosion = 0.0f;
        float temperature = 0.0f;
        float humidity = 0.0f;
        float weirdness = 0.0f;
        float peakValley = 0.0f;
        float river = 0.0f;
        int riverWaterY = 64;
        float ravine = 0.0f;
        float mushroomIsland = 0.0f;
        float macroTemperature = 0.5f;
        float macroHumidity = 0.5f;
        float unclampedHeight = 0.f;
    };
    struct GeneratedChunk {
        int x;
        int z;
        std::vector<Block> blocks;
        std::vector<StructureLootMarker> loot;
        std::vector<StructureMobMarker> mobs;
        bool hasStructure = false;
        std::uint64_t epoch = 0;
    };
    struct MeshInput {
        int x = 0;
        int z = 0;
        std::uint64_t revision = 0;
        std::uint64_t identity = 0;
        std::uint64_t epoch = 0;
        std::shared_ptr<std::atomic<std::uint64_t>> revisionToken;
        int lod=0;
        bool buildingShapes = false;
        bool climateTinted = false;
        std::array<std::array<glm::vec3,4>,3> climateColors{};
        int meshHeight = WORLD_HEIGHT;
        int minimumY = 0;
        std::vector<Block> blocks;
        std::vector<std::uint8_t> packedLight;
    };
    struct MeshOutput {
        int x = 0;
        int z = 0;
        std::uint64_t revision = 0;
        std::uint64_t identity = 0;
        std::uint64_t epoch = 0;
        int lod=0;
        std::vector<VoxelVertex> opaque;
        std::vector<VoxelVertex> water;
        std::vector<PackedTerrainVertex> packedOpaque, packedWater;
        std::vector<std::uint32_t> opaqueIndices,waterIndices;
        MeshBounds opaqueBounds;
        MeshBounds waterBounds;
        float buildMilliseconds = 0.0f;
        std::exception_ptr packingFailure;
    };
    struct FluidCell {
        int x;
        int y;
        int z;

        bool operator==(const FluidCell& other) const {
            return x == other.x && y == other.y && z == other.z;
        }
    };
    struct FluidCellHash {
        std::size_t operator()(const FluidCell& cell) const;
    };

    PerlinNoise terrainNoise_;
    PerlinNoise biomeNoise_;
    PerlinNoise caveNoise_;
    PerlinNoise continentalNoise_;
    PerlinNoise erosionNoise_;
    PerlinNoise temperatureNoise_;
    PerlinNoise humidityNoise_;
    PerlinNoise weirdnessNoise_;
    PerlinNoise ridgeNoise_;
    PerlinNoise riverNoise_;
    PerlinNoise aquiferNoise_;
    PerlinNoise cheeseNoise_;
    PerlinNoise spaghettiNoise_;
    PerlinNoise noodleNoise_;
    CanyonCarver canyonCarver_;
    bool equipmentLoot_ = true;
    StructureGenerator structures_;
    UndergroundStructures underground_;
    UndergroundStructures underground20_;
    UndergroundStructures underground21_;
    UndergroundStructures underground23_;
    UndergroundStructures underground24_;
    UndergroundStructures underground25_;
    const UndergroundStructures& undergroundGenerator() const;
    std::uint32_t seed_ = 0;
    std::uint32_t generationVersion_ = LatestGeneratorVersion;
    std::unordered_map<std::int64_t, std::unique_ptr<Chunk>> chunks_;
    std::unordered_map<std::int64_t, std::unordered_map<std::size_t, Block>> edits_;
    std::unordered_map<BlockEntityPosition, FurnaceData, BlockEntityPositionHash> furnaces_;
    std::unordered_map<BlockEntityPosition, ChestData, BlockEntityPositionHash> chests_;
    std::unordered_map<BlockEntityPosition, BuildingText, BlockEntityPositionHash> buildingTexts_;
    std::vector<std::pair<glm::vec3,ItemStack>> buildingDrops_;
    std::vector<StructureMobMarker> pendingStructureMobs_;
    std::unordered_set<std::uint64_t> pendingStructureMobIds_;
    std::deque<std::int64_t> dirtyQueue_;
    std::unordered_set<std::int64_t> dirtySet_;
    std::deque<glm::ivec2> lightingQueue_;
    std::unordered_set<std::int64_t> lightingSet_;
    std::deque<FluidCell> fluidQueue_;
    std::unordered_set<FluidCell, FluidCellHash> fluidQueued_;
    float fluidUpdateAccumulator_ = 0.0f;
    std::uint64_t fluidTick_ = 0;
    std::unordered_map<FluidCell, std::uint64_t, FluidCellHash> fluidLavaDue_;
    float blockEntityUpdateAccumulator_ = 0.0f;

    mutable std::mutex generationMutex_;
    std::condition_variable generationCv_;
    struct GenerationRequest { int x,y; std::uint64_t epoch; };
    struct RetiredChunkPayload {
        CompactBlocks blocks;
        std::vector<std::uint8_t> light;
        std::vector<std::uint32_t> emitters;
    };
    std::deque<GenerationRequest> generationQueue_;
    std::deque<RetiredChunkPayload> retiredChunkPayloads_;
    std::atomic<unsigned> activePayloadReleases_{0};
    std::deque<GeneratedChunk> completedQueue_;
    std::unordered_set<std::int64_t> pendingKeys_;
    std::vector<glm::ivec2> requestOffsets_;
    std::size_t nextRequestOffset_ = 0;
    int requestRadius_ = -1;
    std::vector<std::thread> workers_;
    std::atomic<std::uint64_t> generationEpoch_{0};
    glm::ivec2 generationCenter_{0};
    int generationLoadRadius_ = 7;
    std::vector<std::thread> meshWorkers_;
    std::atomic<unsigned> generationWorkerLimit_{1}, meshWorkerLimit_{1};
    std::atomic<unsigned> activeGenerationWorkers_{0};
    std::atomic<std::uint64_t> generationCompleted_{0}, meshCompleted_{0}, staleMeshCount_{0};
    std::atomic<std::uint64_t> generationMicroseconds_{0};
    ChunkStreamingQuality streamingQuality_ = ChunkStreamingQuality::Auto;
    StreamingWorkerPlan workerPlan_;
    glm::vec2 streamingForward_{0,-1};
    float streamingFrameMilliseconds_ = 16.f;
    float streamingBudgetMilliseconds_ = 2.f;
    std::chrono::steady_clock::time_point lastStreamingPriority_{};
    std::chrono::steady_clock::time_point lastStreamingSample_{};
    std::uint64_t sampledGeneration_=0,sampledMeshes_=0;
    ChunkStreamingDiagnostics streamingStats_;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> workerFailed_{false};
    std::exception_ptr workerFailure_; // Published once under generationMutex_.
    const char* failedWorker_ = nullptr;
    mutable std::mutex meshMutex_;
    std::condition_variable meshCv_;
    std::deque<MeshInput> meshQueue_;
    mutable std::deque<MeshInput> recycledMeshInputs_;
    std::deque<MeshOutput> completedMeshes_;
    // Returned only after upload/discard; the worker owns buffers while building.
    std::deque<MeshOutput> recycledMeshes_;
    unsigned meshWorkersBusy_ = 0;
    std::unordered_map<std::int64_t, std::uint64_t> pendingMeshKeys_;
    std::unordered_set<std::int64_t> priorityDirtyKeys_;
    std::vector<std::pair<float, std::int64_t>> meshPriorities_;
    std::uint64_t meshEpoch_ = 0;
    std::uint64_t nextMeshIdentity_ = 1;

    int renderDistance_ = 7;
    int simulationDistance_ = 7;
    glm::ivec2 streamCenter_{0,0};
    bool streamCenterValid_=false;
    bool blockLightingDirty_ = false;
    struct BlockLightNode {
        int x;
        int y;
        int z;
        std::uint8_t level;
    };
    // Only the main-thread light solver uses these. The field is bounded by
    // its fixed calculation region; unusually large queues are released.
    std::vector<std::uint8_t> blockLightScratch_;
    std::vector<BlockLightNode> blockLightQueueScratch_;
    mutable std::size_t renderedVertexCount_=0,renderedTriangleCount_=0,frustumCulledCount_=0;
    mutable std::array<std::size_t,4> renderedLodCounts_{};
    mutable int waterSubmissionCount_=0;
    bool waterBatching_=true;
    mutable int renderedChunkCount_ = 0;
    mutable int opaqueSubmissionCount_ = 0;
    const std::uint64_t visibilityIdentity_=[] {static std::atomic<std::uint64_t> next{1};return next.fetch_add(1);}();
    std::uint64_t visibilityRevision_=0;
    int terrainMemoryBudget_=0;
    int terrainLod_=0;glm::vec3 lodCamera_{0};glm::ivec2 lodNearCenter_{INT_MAX,INT_MAX};
    std::size_t lodDisableRemaining_=0;
    std::int64_t lodCursor_=0;
    void updateTerrainLod(const glm::vec3& camera);
    std::vector<std::shared_ptr<TerrainBufferPage>> terrainPages_;
    bool terrainPageTrimmedThisFrame_ = false;
    struct TerrainPageDeletion {
        GLuint vbo=0,ebo=0,vao=0;
        std::size_t vertexBytes=0,indexBytes=0;
    };
    std::deque<TerrainPageDeletion> terrainPageDeletions_;
    std::chrono::steady_clock::time_point terrainReuseUntil_{},nextTerrainDeletion_{};
    void releaseTerrainPageDeletions(bool drain=false);
    struct RetirementFence {
        GLsync handle=nullptr;
        bool complete=false;
        // References exist only in main-thread retirement records.
        ~RetirementFence() { if(handle) glDeleteSync(handle); }
    };
    struct RetiredTerrain {
        std::shared_ptr<TerrainBufferPage> page;
        std::size_t first=0,count=0;
        GLuint vao=0,vbo=0;
        CompactBlocks blocks;
        std::vector<std::uint8_t> light;
        std::vector<std::uint32_t> emitters;
        std::shared_ptr<RetirementFence> fence;
        std::shared_ptr<TerrainBufferPage> waterPage;
        std::size_t waterFirst=0,waterCount=0;
    };
    std::deque<RetiredTerrain> retiredTerrain_;
    void releaseRetiredTerrain(bool drain=false);
    mutable std::vector<TerrainBufferPage*> drawPages_;
    mutable std::uint64_t drawStamp_=0;
    mutable VisibleChunks visibleChunks_;
    mutable glm::mat4 visibleViewProjection_{0};
    mutable glm::vec3 visibleCamera_{0};
    mutable glm::ivec2 visibleCenter_{INT_MAX,INT_MAX};
    mutable int visibleDistance_=-1;
    mutable std::uint64_t visibleRevision_=~std::uint64_t(0);
    float lastChunkRebuildMilliseconds_ = 0.0f;
    float lastMeshUploadMilliseconds_ = 0.0f;
    float lastBlockEditMilliseconds_ = 0.0f;
    std::size_t uploadedVertexCount_ = 0;
    bool synchronousMeshForSmokeTest_ = false;

    static std::int64_t chunkKey(int chunkX, int chunkZ);
    static int floorDiv(int value, int divisor);
    static int floorMod(int value, int divisor);
    std::size_t localIndex(int localX, int y, int localZ) const;

    Chunk* findChunk(int chunkX, int chunkZ);
    const Chunk* findChunk(int chunkX, int chunkZ) const;
    TerrainSample sampleTerrain(int worldX, int worldZ) const;
    std::shared_ptr<const UndergroundPlan> undergroundPlan(int rx,int rz) const;
    bool applyUnderground(int cx,int cz,GeneratedChunk& data) const;
    bool dryUndergroundCave(int x,int y,int z) const;
    bool undergroundReserved(const StructureBox& box) const;
    TerrainSample sampleTerrainLegacy(int worldX, int worldZ) const;
    TerrainSample sampleTerrainModern(int worldX, int worldZ) const;
    TerrainSample sampleTerrainAesthetics(int x,int z,bool evaluateShore=true,bool drainage=true) const;
    TerrainSample sampleTerrainAestheticsUncached(int x,int z,bool evaluateShore,bool drainage) const;
    TerrainSample sampleTerrainDensity(int worldX, int worldZ) const;
    GeneratedChunk generateChunkDataDensity(int chunkX, int chunkZ) const;
    TerrainSample sampleTerrainGeography(int worldX, int worldZ) const;
    float drainageContinent(int x,int z) const;
    StructureTerrain structureTerrainAt(int worldX, int worldZ) const;
    bool explorationStructureReservedAt(int worldX,int worldZ) const;
    GeneratedChunk generateChunkData(int chunkX, int chunkZ) const;
    GeneratedChunk generateChunkDataLegacy(int chunkX, int chunkZ) const;
    GeneratedChunk generateChunkDataModern(int chunkX, int chunkZ) const;
    void workerLoop(unsigned workerIndex);
    void meshWorkerLoop(unsigned workerIndex);
    void reprioritizeStreaming();
    MeshInput captureMeshInput(int chunkX, int chunkZ) const;
    static MeshOutput buildMesh(const MeshInput& input);
    static MeshOutput buildMesh(const MeshInput& input, MeshOutput result);
    void recycleMeshOutput(MeshOutput result);
    void uploadMeshResult(const MeshOutput& result);
    static void packMeshOutput(MeshOutput& result);
    static void packWorkerMesh(MeshOutput& result);
    void startStreamingWorkers(StreamingWorkerPlan maximum);
    void stopStreamingWorkers() noexcept;
    void setStreamingWorkerLimits(unsigned generation, unsigned mesh);
    void reportWorkerFailure(const char* worker) noexcept;
    void uploadSharedMesh(Chunk& chunk,const std::vector<PackedTerrainVertex>& vertices,
                          const std::vector<std::uint32_t>& indices,bool transparent);
    void releaseEmptyTerrainPages();
    void dispatchMeshJobs(int budget);
    void uploadCompletedMeshes(int budget);
    void requestChunksAround(int centerX, int centerZ);
    void rebuildRequestOffsets();
    void discardObsoleteRequests(int centerX, int centerZ);
    void integrateCompleted(int budget, int centerX, int centerZ);
    std::map<std::int64_t,std::vector<AdventureDiscovery>> adventureSites_;
    void initializeGeneratedLoot(const GeneratedChunk& generated);
    void retainGeneratedAutomation(int chunkX,int chunkZ);
    void queueGeneratedMobs(const GeneratedChunk& generated);
    void unloadDistant(int centerX, int centerZ);
    void markDirty(int chunkX, int chunkZ, bool highPriority = false);
    void rebuildChunk(int chunkX, int chunkZ);
    void computeSunlight(Chunk& chunk);
    void computeSunlightColumn(Chunk& chunk, int localX, int localZ);
    void rebuildBlockLighting();
    void queueLightingUpdate(int chunkX, int chunkZ, bool highPriority = true);
    void rebuildBlockLightingNear(int chunkX, int chunkZ);
    void rebuildTouchedChunks(
        int worldX, int worldZ, bool rebuildImmediately, bool highPriority = true,
        bool nearbySkyChanged = false);
    bool setBlockInternal(int x, int y, int z, Block block, bool rebuildImmediately,
                          bool dispatchImmediately = true);
    void queueFluidUpdate(int x, int y, int z);
    void queueFluidNeighborhood(int x, int y, int z);
    void updateFluidCell(const FluidCell& cell);
    void scheduleFluidBoundaryUpdates(int chunkX, int chunkZ);
};
