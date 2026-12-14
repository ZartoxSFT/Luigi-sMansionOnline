#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

#include "recomp/online.h"
#include "recomp/online_interp.h"
#include "recomp/guest_util.h"

#include "port/settings.h"
#include "recomp/coop.h"
#include "recomp/dev_tools.h"
#include "recomp/version.h"
#include "recomp/widescreen.h"
#include <dolphin/pad.h>
#include <imgui.h>
#include <algorithm>
#include <mutex>
#include <array>
#include <map>
#include <set>
#include <tuple>
#include <vector>
#include <cstring>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <string_view>

namespace recomp {
void log(const char* fmt, ...);
}

namespace recomp::mirror {
void drawOnlineGuide(Ctx& c, const char* hook);
}

namespace recomp::online {

namespace {
bool relay() {
    static const char* server = std::getenv("LM_ONLINE_SERVER");
    return server && *server;
}
PADStatus localPad{}, remotePad{};
bool livePeer = false;
u32 peerColor = 0x1000000; // original texture
struct Marker {
    char name[17]{};
    float dx{}, dz{}, height{}, x{}, y{};
    bool onScreen{}, active{}, onGuide{}, guideHeadDrawn{}, sameMap{}, down{}, canRevive{};
    float guideX{}, guideY{};
    std::array<float, 3> world{};
    std::chrono::steady_clock::time_point guideTime{};
    u32 rgb{}, map{}, room{}, roomTitle{255};
    bool peerCutscene{}, canJoinMansion{};
    std::chrono::steady_clock::time_point time{};
};
Marker marker;
std::mutex markerMutex;
bool insideGuideDraw = false;
#ifdef _WIN32
void refreshGuidePeer();
bool localDowned();
void clearFurnitureActors();
#endif
}
namespace {
struct SharedGhost {
    u32 type{}, row{}, actor{}, thought{}, room{}, hp{}, lastReply{};
    u32 color{}, replicaPool{};
    unsigned aiTicks{};
    bool eliteChecked{}, localTest{}, generated{}, major{}, fixedIdentity{};
    bool captured{}, acknowledged{}, pendingFinish{}, tracedPull{}, published{};
    bool rewardRequested{}, rewardGranted{}, rewardDelivered{}, tracedVisible{}, tracedSync{}, tracedRotation{};
    std::chrono::steady_clock::time_point lastSuction{}, lastBeam{}, remoteStateTime{}, lastCombatReply{};
    u32 remoteCombat{};
    u16 bossPreviousPhase = 31, bossHeldPhase = 0xffff;
    u8 bossRevision{}, bossAppliedRevision = 0xff, bossVolleyRemaining{};
    std::chrono::steady_clock::time_point bossHoldStarted{};
    std::chrono::steady_clock::time_point remoteBeamTime{};
    std::array<u32,3> position{}, remotePosition{};
};
std::map<u32, SharedGhost> ghosts; // Local pool record to stable map placement.
// The ordinary generator's native spawn action can be retried on a peer.
struct GhostGenerator {
    u32 strategy{}, actor{}, type{}, room{};
};
std::map<u32, GhostGenerator> ghostGenerators;
std::map<std::pair<u32, u32>, u32> scriptedSpawnOrdinals; // room and native ghost type
struct PendingSpawn {
    u32 room{}, type{}, row{};
};
std::vector<PendingSpawn> pendingSpawns;
struct ScriptedGhostSnapshot {
    u32 room, type, row, hp, combat;
    std::array<u32, 3> position;
    std::chrono::steady_clock::time_point received;
};
std::map<std::tuple<u32, u32, u32>, ScriptedGhostSnapshot> scriptedSnapshots;
std::map<u32, u32> encounterActors; // native thought -> actor, before the script activates it
std::map<std::tuple<u32, u32, u32>, std::chrono::steady_clock::time_point> missingScriptedGhosts;
std::vector<std::pair<u32, u32>> retiredReplicas; // manager pool and expected thought

constexpr std::array<u32, 3> kActorRotationFields{0x84, 0x88, 0x8c};
constexpr u32 kNoMotion = 0xffffffff;
using MotionKey = std::pair<u32, u32>; // character type and motion slot
std::set<MotionKey> knownMotions;
struct RemoteMotion {
    u32 map{}, room{}, slot{}, frame{}, sequence{};
    std::chrono::steady_clock::time_point time{};
    std::array<u16, 3> rotation{};
    bool hasRotation{};
};
std::map<u32, RemoteMotion> remoteMotions; // zero is the other Luigi
u32 completingRemoteThought = 0;
bool replayingBeam = false;
struct Placement { u32 type, row; };
std::map<u32, Placement> placements;
struct ElementHit {
    u32 ticket{}, map{}, room{}, type{}, row{}, message{};
    std::chrono::steady_clock::time_point time{};
};
std::array<ElementHit, 12> sentHits{}, receivedHits{};
unsigned nextSentHit{}, nextReceivedHit{};
bool replayingElement = false;
struct CandleChange {
    u32 ticket{}, map{}, room{}, state{};
    std::array<u32, 3> position{};
    std::chrono::steady_clock::time_point time{};
    bool applied{};
};
std::array<CandleChange, 12> sentCandles{}, receivedCandles{};
unsigned nextSentCandle{}, nextReceivedCandle{};
struct Chest {
    u32 thought, actor, room;
    bool opened;
};
std::map<u32, Chest> chests;

// The Wind Waker Online palette, including white, silver, dark grey and obsidian.
constexpr std::array<u32, 20> kEliteColors{
    0xD7263D, 0xFF7F11, 0xFFC300, 0x9BE931, 0x1E9E5A,
    0x14A098, 0x1FD1E0, 0x2F80ED, 0x2238C9, 0x4A2C9E,
    0x9B45E4, 0xE040C8, 0xFF8FC1, 0xFF6F59, 0x7A4A24,
    0x7D7F2A, 0xF5F5F5, 0xA9B0BA, 0x3B3D42, 0x1B1B22,
};

// The high bits separate map placements, scripted spawns and generator spawns.
constexpr u32 kScriptedRow = 0x4000, kGeneratedRow = 0x8000;
constexpr u32 kPortraitRow = kGeneratedRow - 1;
constexpr u32 kCaptured = 1, kGhostOwner = 2, kCaptureReward = 4;
constexpr u32 kSuction = 8, kBeam = 16, kVisibleBody = 32, kMajor = 64, kTargetsPartner = 128;
constexpr u32 kCooperativePull = 1u << 24, kDormant = 1u << 25;
constexpr u32 kReplicaReport = 1u << 24; // Client-to-relay only.
constexpr auto kGhostDrawHold = std::chrono::milliseconds(1100);
constexpr u32 kArenaAttack = 1u << 31, kBossPreviousMask = 31u << 25;
constexpr u32 kBossAttackMask = kArenaAttack | kBossPreviousMask;
constexpr u32 kChaunceyType = 64, kChaunceyMap = 10;
constexpr u32 kBogmire = 213, kBoolossus = 220, kKingBoo = 221;
constexpr u32 kBowserBody = 230;
struct ArenaStrategy { u32 type, map, vtable; u16 maxPhase; };
constexpr ArenaStrategy kArenaStrategies[] {
    {kChaunceyType, kChaunceyMap, 0x803486c8, 22},
    {kBogmire, 13, 0x8033cec4, 8},
    {kBoolossus, 11, 0x8036a130, 13},
    {kKingBoo, 9, 0x80365af8, 5},
    {kBowserBody, 9, 0x80349bbc, 27},
};
constexpr u16 kVolleySetup = 7, kVolley = 8, kVolleyRecovery = 9, kAfterVolley = 10;
constexpr u32 kCombatBits = kSuction | kBeam | kVisibleBody | kMajor | kTargetsPartner | 0x00ffff00;
constexpr u32 kGhostReport = 0x4c4d4735, kGhostReply = 0x4c4d5235;

bool smallSpecies(u32 type) {
    if (type >= 0x29c8 / 0x1c) return false;
    const u32 name = rd32(VA(0x8033B590) + 0x1c * type + 0x18);
    if (!gu::inMem1(name)) return false;
    const std::string_view species(gstr(name));
    return species == "yapoo1" || species == "topoo1";
}

bool ordinaryGhost(u32 type) {
    if (type <= 1 || type >= 0x29c8 / 0x1c) return false;
    const u32 record = VA(0x8033B590) + 0x1c * type;
    return (rd16(record + 8) & 8) && rd16(record + 0x14) == 2;
}

// The four boss arenas have their own end-of-fight scripts. The remaining
// portraits finish through the same EnThought capture message as small ghosts.
bool arenaBoss(u32 type) {
    return std::ranges::any_of(kArenaStrategies, [type](const auto& boss) { return boss.type == type; });
}

const ArenaStrategy* arenaStrategy(u32 strategy, u32 type, u32 map) {
    if (!gu::inMem1(strategy)) return nullptr;
    const u32 table = rd32(strategy);
    for (const auto& boss : kArenaStrategies)
        if (boss.type == type && boss.map == map && table == boss.vtable) return &boss;
    return nullptr;
}

bool directThought(const SharedGhost& ghost) { return ghost.localTest || ghost.generated || ghost.fixedIdentity; }

auto findGhost(u32 thought) {
    auto entry = ghosts.find(thought);
    if (entry == ghosts.end()) entry = ghosts.find(rd32(thought + 0x80c));
    return entry;
}

u32 ghostThought(u32 key, const SharedGhost& ghost) {
    return directThought(ghost) ? key : rd32(key);
}

u32 ghostPhase(u32 thought) {
    const u32 strategy = rd32(thought + 0x800);
    return gu::inMem1(strategy) ? std::min(u32(rd16(strategy + 0xe)), 255u) : 255u;
}

// Verified against the PAL state table at 80348230. Cinematics,
// capture states and death retain their native triggers.
bool chaunceyAttackEdge(u16 from, u16 to) {
    switch (from) {
    case 2: return to == 3 || to == 4 || to == 5 || to == kVolleySetup;
    case 4: return to == 2 || to == kVolleySetup;
    case 5: return to == 2;
    case 6: return to == 2 || to == kVolley;
    case kVolleySetup: return to == kVolley;
    case 9: return to == kAfterVolley;
    case kAfterVolley: return to == 11;
    case 11: return to == 2 || to == 6;
    default: return false;
    }
}

bool arenaAttackEdge(u32 type, u16 from, u16 to) {
    if (type == kChaunceyType) return chaunceyAttackEdge(from, to);
    // Edges from the PAL behaviour tables. Entry functions perform setup of
    // attacks, whereas damage, cinematics and death still use local events.
    switch (type) {
    case kBogmire:
        return (from == 1 && to == 2) || (from == 3 && to == 4) || (from == 4 && to == 1);
    case kBoolossus:
        return (from == 2 && to == 3) || (from == 3 && to == 6) ||
               (from == 6 && to == 4) || (from == 4 && to == 7) || (from == 8 && to == 3);
    case kKingBoo:
        return from == 2 && to == 1;
    case kBowserBody:
        switch (from) {
        case 2: return to == 3 || to == 14;
        case 3: return to == 4 || to == 12;
        case 4: return to == 5;
        case 5: return to == 6;
        case 6: return to == 7;
        case 7: return to == 8;
        case 12: return to == 3 || to == 13;
        case 13: return to == 14 || to == 15;
        case 14: return to == 15;
        case 15: return to == 4 || to == 11 || to == 12;
        case 16: return to == 4 || to == 12 || to == 17;
        case 17: case 22: return to == 4 || to == 12;
        case 18: return to == 19;
        case 19: return to == 4 || to == 12;
        default: return false;
        }
    default:
        return false;
    }
}

SharedGhost* arenaGhost(u32 strategy, bool registerBoss = false) {
    if (!relay() || !ver::pal() || !gu::inMem1(strategy)) return nullptr;
    const u32 map = rd32(VA(0x804D80C8));
    if (map < 9 || map > 13) return nullptr;
    const u32 thought = rd32(strategy + 4);
    if (!gu::inMem1(thought) || rd32(thought + 0x800) != strategy) return nullptr;
    const u32 actor = rd32(thought + 0x808);
    if (!gu::inMem1(actor)) return nullptr;
    const u32 type = rd32(actor + 0x3c);
    if (!arenaStrategy(strategy, type, map)) return nullptr;
    auto it = findGhost(thought);
    if (it == ghosts.end() && registerBoss) {
        majorGhostSpawn(thought, type);
        it = findGhost(thought);
    }
    if (it == ghosts.end() || it->second.type != type || it->second.thought != thought) return nullptr;
    return &it->second;
}

bool followArenaAttack(const SharedGhost& ghost) {
    return livePeer && (ghost.remoteCombat & kArenaAttack) &&
        std::chrono::steady_clock::now() - ghost.remoteStateTime < std::chrono::milliseconds(220);
}

bool holdArenaPhase(u32 strategy, SharedGhost& ghost, u16 phase) {
    if (ghost.bossHeldPhase != phase) ghost.bossHeldPhase = 0xffff;
    if (!followArenaAttack(ghost) || gu::inMem1(rd32(strategy + 0x14))) return false;

    const u16 canonical = u16((ghost.remoteCombat >> 16) & 255u);
    const u16 departure = u16((ghost.remoteCombat >> 25) & 31u);
    const u8 revision = u8((ghost.remoteCombat >> 11) & 31u);
    const u16 pending = rd16(strategy + 0xc);
    if (ghost.type == kBogmire && phase == 2 && canonical == 3 && departure == 2) {
        // Phase 2 removes the selected shadow and plays its effect before
        // entering phase 3. Let that native path run on the peer as well.
        const u32 index = rd32(strategy + 0x1e0);
        if (index < 7) {
            const u32 slot = rd32(strategy + 0x1e4 + 4 * index);
            if (slot < 256) {
                const u32 shadow = rd32(VA(0x803D48A0) + 4 * slot);
                const u32 type = gu::inMem1(shadow) ? rd32(shadow + 0x3c) : 0;
                if (type == 211 || type == 212)
                    wr8(shadow + 0xe3, 0x10);
            }
        }
        return false;
    }
    if (ghost.type == kBoolossus && phase == 7 && canonical == 8 && departure == 7)
        wr32(strategy + 0x10, std::max(rd32(strategy + 0x10), 121u));
    const bool canonicalRecovering = departure == kVolley &&
        (canonical == kVolleyRecovery || canonical == kAfterVolley);
    if (ghost.type == kChaunceyType && phase == kVolley && (canonical == kVolley || canonicalRecovering)) {
        const u32 remaining = rd32(strategy + 0x1f4);
        const u32 expected = (ghost.remoteCombat >> 8) & 7;
        if (remaining <= 5 && (pending == 0xffff || pending == kVolleyRecovery || pending == kAfterVolley)) {
            // Keep the volley behaviour running while the owner is still firing
            // or while this side has releases to replay. Holding the entire
            // strategy here would also stop the native ball spawner.
            if (canonicalRecovering && remaining <= expected) wr16(strategy + 0xc, canonical);
            else wr16(strategy + 0xc, 0xffff);
        }
        return false;
    }
    if (pending != 0xffff && !arenaAttackEdge(ghost.type, phase, pending)) return false;
    if (phase != canonical && departure == phase && ghost.bossAppliedRevision != revision &&
        arenaAttackEdge(ghost.type, phase, canonical)) {
        if (ghost.type == kBowserBody && phase == 18 && canonical == 19 &&
            pending != 19) return false;
        if (ghost.type == kChaunceyType && canonical == kVolleySetup) wr32(strategy + 0x1f4, 5);
        const u32 balls = ghost.type == kChaunceyType ? rd32(strategy + 0x1f4) : 0;
        if (ghost.type != kChaunceyType || canonical != kVolley || (balls > 0 && balls <= 5)) {
            wr16(strategy + 0xc, canonical);
            ghost.bossAppliedRevision = revision;
            ghost.bossHeldPhase = 0xffff;
            if (std::getenv("LM_ONLINE_TRACE_GHOSTS"))
                log("[online] boss type %u followed native phase %u -> %u", ghost.type, phase, canonical);
        }
        return false;
    }
    if (pending == 0xffff || phase != canonical) return false;
    const auto now = std::chrono::steady_clock::now();
    if (ghost.bossHeldPhase != phase) {
        ghost.bossHeldPhase = phase;
        ghost.bossHoldStarted = now;
    }
    // A brief upper bound lets the local fight recover if the last state was
    // dropped or the authority entered a cinematic instead.
    return now - ghost.bossHoldStarted < std::chrono::milliseconds(550);
}

u32 eliteHash(u32 value) {
    value = (value ^ (value >> 16)) * 0x7feb352du;
    value = (value ^ (value >> 15)) * 0x846ca68bu;
    return value ^ (value >> 16);
}

bool bindGhostActor(SharedGhost& ghost, u32 thought) {
    if (!gu::inMem1(thought)) return false;
    const u32 actor = rd32(thought + 0x808);
    if (!gu::inMem1(actor) || rd32(actor + 0x3c) != ghost.type) return false;
    ghost.actor = actor;
    ghost.thought = thought;
    ghost.room = rd8(actor + 0xb4);
    if (ver::pal() && !ghost.major && !ghost.eliteChecked) {
        const u32 hp = rd16(actor + 0xfc);
        if (hp > 0) {
            ghost.eliteChecked = true;
            const u32 map = rd32(VA(0x804D80C8));
            const u32 seed = eliteHash(map * 0x9e3779b9u ^ ghost.type * 0x85ebca6bu ^ ghost.row);
            const u32 eliteChancePercent = soloEliteTest() ? 50 : 5;
            if (smallSpecies(ghost.type) && hp < 99 && seed % 100 < eliteChancePercent) {
                ghost.color = kEliteColors[eliteHash(seed + 0x9e3779b9u) % kEliteColors.size()];
                const u32 increased = std::min(99u, hp + (hp + 1) / 2);
                wr16(actor + 0xfc, increased);
                wr32(thought + 0x89c, increased);
                if (std::getenv("LM_ONLINE_TRACE_GHOSTS"))
                    log("[online] elite ghost: map %u room %u row %u HP %u -> %u color #%06X",
                        map, ghost.room, ghost.row, hp, increased, ghost.color);
            }
        }
    }
    return true;
}
}

u32 eliteColor(u32 actor) {
    if ((!relay() && !soloEliteTest()) || !ver::pal() || !gu::inMem1(actor)) return 0;
    for (const auto& [pool, ghost] : ghosts) {
        if (ghost.actor != actor || !ghost.color || ghostThought(pool, ghost) != ghost.thought ||
            rd32(ghost.thought + 0x808) != actor) continue;
        return ghost.color;
    }
    return 0;
}

HLE(update__22EnemyStrategyDecoratorFv) {
    const u32 strategy = c.r[3];
    auto* boss = arenaGhost(strategy, true);
    const u16 previous = boss ? rd16(strategy + 0xe) : 0xffff;
    if (boss && holdArenaPhase(strategy, *boss, previous)) return;
    const bool tracked = boss != nullptr;
    callOriginal(c, "update__22EnemyStrategyDecoratorFv");
    if (tracked)
        if (auto* current = arenaGhost(strategy); current && previous != rd16(strategy + 0xe)) {
            current->bossPreviousPhase = previous <= 27 ? previous : 31;
            current->bossRevision = (current->bossRevision + 1) & 31;
            if (current->type == kChaunceyType && previous == kVolley)
                current->bossVolleyRemaining = u8(std::min(rd32(strategy + 0x1f4), 5u));
            if (current->type == kBowserBody && previous == 19)
                current->bossVolleyRemaining = u8(std::min(rd32(strategy + 0x22c), 3u));
        }
}

namespace {
void finishAnteroomAppearance(u32 strategy) {
    if (!relay() || !ver::pal() || !gu::inMem1(strategy) || rd32(strategy) != 0x8034c764 ||
        rd32(VA(0x804D80C8)) != 2 || rd16(strategy + 0xc) != 0xffff ||
        gu::inMem1(rd32(strategy + 0x14))) return;

    const u32 thought = rd32(strategy + 4);
    if (!gu::inMem1(thought) || rd32(thought + 0x800) != strategy) return;
    const auto entry = ghosts.find(thought);
    if (entry == ghosts.end()) return;
    const auto& ghost = entry->second;
    if (ghost.type != 11 || ghost.room != 42 || !(ghost.row & kScriptedRow) ||
        ghost.captured || ghost.pendingFinish || !gu::inMem1(ghost.actor) ||
        rd32(thought + 0x808) != ghost.actor || !rd16(ghost.actor + 0xfc)) return;
    const u32 local = coop::cachedPlayer(0);
    if (!gu::inMem1(local) || rd8(local + 0xb4) != ghost.room || (rd32(local + 0x40) & 0x10)) return;

    const u16 state = rd16(strategy + 0xe);
    const u32 frames = rd32(strategy + 0x10);
    // The entrance effect can finish without the script releasing an extra
    // ghost. Move through the original states so the model and AI both start.
    u16 next = 0xffff;
    if (state == 4 && frames >= 60) next = 5;
    if (state == 5 && frames >= 150 && rd8(ghost.actor + 0xe3) == 0) next = 4;
    if (next == 0xffff) return;
    wr16(strategy + 0xc, next);
    if (std::getenv("LM_ONLINE_TRACE_GHOSTS"))
        log("[online] native ghost appearance: room %u row %u phase %u -> %u", ghost.room, ghost.row, state, next);
}
}

HLE(update__13EnemyStrategyFv) {
    const u32 strategy = c.r[3];
    if (relay() && ver::pal() && gu::inMem1(strategy) && rd16(strategy + 0xe) == 4) {
        const u32 pending = rd32(strategy + 4);
        if (gu::inMem1(pending) && rd32(pending + 0x800) == strategy) registerEncounterGhost(pending);
    }
    finishAnteroomAppearance(strategy);
    callOriginal(c, "update__13EnemyStrategyFv");
    if ((!relay() && !soloEliteTest()) || !ver::pal() || !gu::inMem1(strategy)) return;
    const u32 thought = rd32(strategy + 4);
    if (!gu::inMem1(thought) || rd32(thought + 0x800) != strategy) return;
    if (relay()) {
        const u32 actor = rd32(thought + 0x808);
        const u32 type = gu::inMem1(actor) ? rd32(actor + 0x3c) : 0;
        if (type == 11 && rd32(strategy) == 0x8034c764 && encounterActors.size() < 128)
            encounterActors.insert_or_assign(thought, actor);
        const u32 map = rd32(VA(0x804D80C8));
        if (arenaBoss(type) && map >= 9 && map <= 13 &&
            (type != kBowserBody || arenaStrategy(strategy, type, map)) &&
            findGhost(thought) == ghosts.end())
            majorGhostSpawn(thought, type);
    }
    auto it = findGhost(thought);
    if (it == ghosts.end()) {
        registerEncounterGhost(thought);
        it = ghosts.find(thought);
    }
    if (it == ghosts.end() || rd16(strategy + 0xc) != 0xffff ||
        gu::inMem1(rd32(strategy + 0x14))) return;
    auto& ghost = it->second;
    if (ghost.thought != thought || !ghost.color || ghost.captured ||
        ghostThought(it->first, ghost) != thought || rd32(thought + 0x808) != ghost.actor ||
        rd16(ghost.actor + 0xfc) == 0 || ++ghost.aiTicks % 3 != 0) return;
    // Let the native strategy see each timer value and run each transition
    // exactly once. The tug-of-war remains on the original cadence.
    const Ctx after = c;
    c.r[3] = strategy;
    callOriginal(c, "update__13EnemyStrategyFv");
    c = after;
}

bool soloEliteTest() {
    static const char* value = std::getenv("LM_SOLO_ELITE_TEST");
    return value && std::string_view(value) == "1" && !enabled();
}

int smallGhostCount() {
    static const int count = [] {
        const char* value = std::getenv("LM_SMALL_GHOST_COUNT");
        return value ? std::clamp(std::atoi(value), 1, 4) : 1;
    }();
    return enabled() || soloEliteTest() ? count : 1;
}

void resetGhosts() {
    ghosts.clear();
    ghostGenerators.clear();
    scriptedSpawnOrdinals.clear();
    pendingSpawns.clear();
    scriptedSnapshots.clear();
    encounterActors.clear();
    missingScriptedGhosts.clear();
    retiredReplicas.clear();
    remoteMotions.clear();
    knownMotions.clear();
    placements.clear();
    sentHits = {};
    receivedHits = {};
    sentCandles = {};
    receivedCandles = {};
    chests.clear();
#ifdef _WIN32
    clearFurnitureActors();
#endif
}

void registerEncounterGhost(u32 thought) {
    const bool solo = soloEliteTest();
    if ((!solo && !relay()) || !ver::pal() || !gu::inMem1(thought)) return;
    const u32 pool = rd32(thought + 0x80c);
    if (ghosts.contains(pool)) return;
    const u32 actor = rd32(thought + 0x808);
    if (!gu::inMem1(actor)) return;
    if (auto existing = ghosts.find(thought); existing != ghosts.end()) {
        if (existing->second.actor == actor) return;
        ghosts.erase(existing);
    }
    const u32 type = rd32(actor + 0x3c);
    if (solo ? !smallSpecies(type) : !ordinaryGhost(type)) return;
    const s16 hp = s16(rd16(actor + 0xfc));
    if (hp < 2 || hp >= 100) return;
    for (const auto& [key, ghost] : ghosts) {
        if (ghost.actor == actor && rd32(ghost.thought + 0x808) == actor &&
            ghostThought(key, ghost) == ghost.thought) return;
    }
    u32 row = thought;
    if (!solo) {
        const u32 local = coop::cachedPlayer(0);
        const u32 room = rd8(actor + 0xb4);
        const u32 flags = rd32(actor + 0x40);
        const u32 phase = ghostPhase(thought);
        if (!gu::inMem1(local) || rd32(VA(0x804D80C8)) != 2 || room != rd8(local + 0xb4) ||
            (flags & 0x6000) || phase < 4 || phase == 255) return;
        // If the script starts after a replica was created, keep the same
        // network identity and let the genuine encounter actor take over.
        for (auto old = ghosts.begin(); old != ghosts.end(); ++old) {
            const auto& replica = old->second;
            if (replica.room != room || replica.type != type || !replica.replicaPool ||
                replica.captured || replica.pendingFinish ||
                std::chrono::steady_clock::now() - replica.lastSuction < std::chrono::milliseconds(240)) continue;
            if (rd32(replica.replicaPool) != replica.thought || rd32(replica.replicaPool + 4) != 2) continue;
            auto inherited = replica;
            retiredReplicas.emplace_back(inherited.replicaPool, inherited.thought);
            inherited.replicaPool = 0;
            inherited.tracedVisible = false;
            ghosts.erase(old);
            bindGhostActor(inherited, thought);
            ghosts.emplace(thought, inherited);
            if (std::getenv("LM_ONLINE_TRACE_GHOSTS"))
                log("[online] native encounter took over its replica: room %u row %u", room, inherited.row);
            return;
        }
        // A room script may move its ghosts on the very frame they activate.
        // Use the encounter's order for each species, independently of position.
        auto& next = scriptedSpawnOrdinals[{room, type}];
        if (next >= kScriptedRow - 1) return;
        row = kScriptedRow | next++;
    }
    auto& ghost = ghosts.emplace(thought, SharedGhost{type, row}).first->second;
    ghost.localTest = solo;
    ghost.fixedIdentity = !solo;
    bindGhostActor(ghost, thought);
    if (!solo && std::getenv("LM_ONLINE_TRACE_GHOSTS"))
        log("[online] scripted ghost type %u room %u spawn %u", type, ghost.room, row);

}

HLE(palfn_800C5A3C) {
    const u32 generator = c.r[3], type = c.r[4];
    const bool track = relay() && rd32(VA(0x804D80C8)) == 2 && ordinaryGhost(type);
    const u32 row = track ? rd32(generator + 0x80c) : 0;
    const u32 ordinal = track ? rd32(generator + 0x860) : 0;
    if (track && row < 256 && c.lr == 0x800c68fc) {
        // The native caller keeps the generator strategy in r30 and supplies
        // the position itself after the normal spawn routine returns.
        const u32 strategy = c.r[30], local = coop::cachedPlayer(0);
        if (gu::inMem1(strategy) && gu::inMem1(local) && rd32(strategy + 8) == generator)
            ghostGenerators.insert_or_assign(row, GhostGenerator{strategy, generator, type, rd8(local + 0xb4)});
    }
    callOriginal(c, "palfn_800C5A3C");
    const u32 thought = c.r[3];
    if (!track || row >= 256 || ordinal >= 128 || !gu::inMem1(thought)) return;
    auto& ghost = ghosts.insert_or_assign(thought, SharedGhost{type, kGeneratedRow | (row << 7) | ordinal}).first->second;
    ghost.generated = true;
    bindGhostActor(ghost, thought);
    if (std::getenv("LM_ONLINE_TRACE_GHOSTS"))
        log("[online] generator %u spawn %u type %u synchronized as %u", row, ordinal, type, ghost.row);
}

void majorGhostSpawn(u32 thought, u32 type) {
    if (!relay() || !ver::pal() || !gu::inMem1(thought)) return;
    if (const auto it = findGhost(thought); it != ghosts.end() && it->second.major) return;
    auto& ghost = ghosts.insert_or_assign(thought, SharedGhost{type, kPortraitRow}).first->second;
    ghost.major = true;
    ghost.fixedIdentity = true;
    bindGhostActor(ghost, thought);
    if (ghost.actor && std::getenv("LM_ONLINE_TRACE_GHOSTS"))
        log("[online] portrait/boss type %u room %u HP %u", type, ghost.room, rd16(ghost.actor + 0xfc));
}

void ghostPlaced(u32 pool, u32 type, u32 row, bool major) {
    if (!relay() && !soloEliteTest()) return;
    ghosts.erase(pool); // The game recycles pool records.
    placements.erase(pool);
    if (type >= 0x29c8 / 0x1c || row >= kScriptedRow || type <= 1) return;
    placements.insert_or_assign(pool, Placement{type, row});
    if (major) {
        majorGhostSpawn(rd32(pool), type);
        return;
    }
    if (soloEliteTest() ? !smallSpecies(type) : !ordinaryGhost(type)) return;
    auto& ghost = ghosts.emplace(pool, SharedGhost{type, row}).first->second;
    bindGhostActor(ghost, rd32(pool));
    if (std::getenv("LM_ONLINE_TRACE_GHOSTS"))
        log("[online] ghost placement type %u: pool %08x, row %u, major %u", type, pool, row, unsigned(major));
}

bool prepareChaunceyVolley(u32 strategy) {
    auto* ghost = arenaGhost(strategy);
    if (!ghost || ghost->type != kChaunceyType || !followArenaAttack(*ghost) || rd16(strategy + 0xe) != kVolley) return false;
    const u32 phase = (ghost->remoteCombat >> 16) & 255;
    const u32 departure = (ghost->remoteCombat >> 25) & 31;
    if (phase != kVolley && !(departure == kVolley && (phase == kVolleyRecovery || phase == kAfterVolley))) return false;
    const u32 remaining = rd32(strategy + 0x1f4);
    if (remaining == 0 || remaining > 5) return false;
    const u32 expected = (ghost->remoteCombat >> 8) & 7;
    const float threshold = float(67 + 30 * (5 - remaining));
    const u32 lane = (5 - remaining) % 3;
    if (!gu::inMem1(rd32(strategy + 0x210 + 4*lane)) ||
        !gu::inMem1(rd32(strategy + 0x21c + 4*lane))) return false;
    if (remaining <= expected) {
        // Preserve the native motion update but hold immediately before the release.
        if (gu::rdf(strategy + 0x1ec) >= threshold - 1.0f) gu::wrf(strategy + 0x1ec, threshold - 2.0f);
        return false;
    }
    // Let the original routine spawn exactly one ball, including its effect,
    // start position, animation, and final transition to recovery.
    gu::wrf(strategy + 0x1ec, threshold);
    return true;
}

HLE(palfn_8013CA84) {
    const u32 strategy = c.r[3];
    if (c.lr == 0x8013b390) {
        if (auto* boss = arenaGhost(strategy); boss && boss->type == kBoolossus && followArenaAttack(*boss)) {
            const u32 phase = (boss->remoteCombat >> 16) & 255;
            const u32 departure = (boss->remoteCombat >> 25) & 31;
            if (phase == 7 || (phase == 8 && departure == 7)) {
                c.r[3] = phase == 8;
                if (phase == 8 && std::getenv("LM_ONLINE_TRACE_GHOSTS"))
                    log("[online] Boolossus replayed the split");
                return;
            }
        }
    }
    callOriginal(c, "palfn_8013CA84");
}

HLE(palfn_8009B2CC) {
    // At this one call site, a nonzero result releases the next bomb.
    const u32 strategy = c.r[29];
    if (c.lr == 0x800a8e44) {
        if (auto* boss = arenaGhost(strategy); boss && boss->type == kBowserBody &&
            followArenaAttack(*boss)) {
            const u32 phase = (boss->remoteCombat >> 16) & 255;
            const u32 previous = (boss->remoteCombat >> 25) & 31;
            if (phase == 19 || previous == 19) {
                const u32 remaining = rd32(strategy + 0x22c);
                const u32 expected = (boss->remoteCombat >> 8) & 7;
                if (remaining > 0 && remaining <= 3) {
                    const u32 index = 3 - remaining;
                    if (gu::inMem1(rd32(strategy + 0x1ac + index * 4)) &&
                        gu::inMem1(rd32(strategy + 0x1c0 + index * 4))) {
                        c.f[1] = remaining > expected ? 1.0 : 0.0;
                        if (remaining > expected && std::getenv("LM_ONLINE_TRACE_GHOSTS"))
                            log("[online] Bowser replayed bomb %u of 3", index + 1);
                        return;
                    }
                }
            }
        }
    }
    callOriginal(c, "palfn_8009B2CC");
}

void ghostVacuumTick(u32 actor) {
    if (!relay()) return;
    for (auto& [key, ghost] : ghosts)
        if (ghost.actor == actor && !ghost.captured && ghostThought(key, ghost) == ghost.thought &&
            rd32(ghost.thought + 0x950) == 0)
            ghost.lastSuction = std::chrono::steady_clock::now();
}

int ghostSuctionOwner(u32 thought) {
    if (!relay() || !gu::inMem1(thought)) return -1;
    const auto it = findGhost(thought);
    if (it == ghosts.end() || it->second.thought != thought || it->second.captured) return -1;
    const auto& ghost = it->second;
    const auto now = std::chrono::steady_clock::now();
    if ((ghost.remoteCombat & kSuction) &&
        now - ghost.remoteStateTime < std::chrono::milliseconds(240)) return 1;
    if (now - ghost.lastSuction < std::chrono::milliseconds(140)) return 0;
    return -1;
}

bool waitingForRemoteCapture(u32 thought) {
    return thought != completingRemoteThought && ghostSuctionOwner(thought) == 1;
}

bool ghostCooperativePull(u32 actor) {
    if (!relay()) return false;
    const auto now = std::chrono::steady_clock::now();
    for (const auto& [key, ghost] : ghosts)
        if (!ghost.major && ghost.actor == actor && !ghost.captured &&
            ghostThought(key, ghost) == ghost.thought &&
            (ghost.remoteCombat & (kGhostOwner | kCooperativePull)) == (kGhostOwner | kCooperativePull) &&
            now - ghost.lastSuction < std::chrono::milliseconds(140) &&
            now - ghost.lastCombatReply < std::chrono::milliseconds(180)) return true;
    return false;
}

bool remoteGhostBeam(u32 thought) {
    if (!relay() || !gu::inMem1(thought)) return false;
    const auto it = findGhost(thought);
    return it != ghosts.end() && it->second.thought == thought &&
        std::chrono::steady_clock::now() - it->second.remoteBeamTime < std::chrono::milliseconds(130);
}

u32 ghostDrawAlpha(u32 actor, u32 alpha) {
    static const bool trace = std::getenv("LM_ONLINE_TRACE_GHOSTS") != nullptr;
    if (relay() && trace && alpha) {
        for (auto& [key, ghost] : ghosts) {
            if (ghost.actor != actor || ghost.tracedVisible || ghostThought(key, ghost) != ghost.thought) continue;
            ghost.tracedVisible = true;
            log("[online] ghost body visible: room %u row %u alpha %u", ghost.room, ghost.row, alpha);
            break;
        }
    }
    return alpha;
}

void drawGhostPass(Ctx& c) {
    struct Appearance { u32 actor, flags; u8 alpha; };
    std::vector<Appearance> saved;
    if (relay() && ver::pal()) {
        const auto now = std::chrono::steady_clock::now();
        for (const auto& [key, ghost] : ghosts) {
            if (ghost.major || ghost.captured || !gu::inMem1(ghost.actor) ||
                now - ghost.remoteStateTime >= kGhostDrawHold ||
                ghostThought(key, ghost) != ghost.thought || rd32(ghost.thought + 0x808) != ghost.actor) continue;
            const u32 actor = ghost.actor;
            const u32 flags = rd32(actor + 0x40);
            const u8 alpha = rd8(actor + 0xe3);
            const bool show = (ghost.remoteCombat & kVisibleBody) != 0;
            const u32 drawFlags = show ? flags & ~0x6000u : flags | 0x4000u;
            const u8 drawAlpha = show ? u8(ghost.remoteCombat >> 8) : 0;
            if (flags != drawFlags || alpha != drawAlpha) {
                saved.push_back({actor, flags, alpha});
                wr32(actor + 0x40, drawFlags);
                wr8(actor + 0xe3, drawAlpha);
            }
        }
    }
    callOriginal(c, "fn_80060E70");
    for (const auto& [actor, flags, alpha] : saved) {
        wr32(actor + 0x40, flags);
        wr8(actor + 0xe3, alpha);
    }
}

void elementHit(u32 thought, u32 message) {
    if (!relay() || !ver::pal() || replayingElement || message < 13 || message > 18 || !gu::inMem1(thought)) return;
    const u32 pool = rd32(thought + 0x80c);
    const auto placement = placements.find(pool);
    const auto ghost = findGhost(thought);
    const bool tracked = ghost != ghosts.end() && ghost->second.thought == thought &&
                         !ghost->second.localTest && ghostThought(ghost->first, ghost->second) == thought;
    if (!tracked && (placement == placements.end() || rd32(pool) != thought)) return;
    const auto [type, row] = tracked ? Placement{ghost->second.type, ghost->second.row} : placement->second;
    const u32 local = coop::cachedPlayer(0), actor = rd32(thought + 0x808);
    if (!gu::inMem1(local) || !gu::inMem1(actor) || rd32(actor + 0x3c) != type ||
        rd8(local + 0xb4) != rd8(actor + 0xb4)) return;
    constexpr u32 modes[]{2, 4, 3};
    const u32 mode = modes[(message - 13) % 3];
    if (rd32(local + 0x1184) != mode ||
        (message <= 15 && rd32(local + 0x1180) != mode)) return;
    if (std::hypot(gu::rdf(local + 0x44) - gu::rdf(actor + 0x44),
                   gu::rdf(local + 0x48) - gu::rdf(actor + 0x48),
                   gu::rdf(local + 0x4c) - gu::rdf(actor + 0x4c)) > 1600.f) return;
    const auto now = std::chrono::steady_clock::now();
    const u32 room = rd8(actor + 0xb4), map = rd32(VA(0x804D80C8));
    for (const auto& hit : sentHits)
        if (hit.map == map && hit.room == room && hit.type == type && hit.row == row &&
            hit.message == message && now - hit.time < std::chrono::milliseconds(170)) return;
    const auto stamp = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count();
    const u32 slot = nextSentHit++ % sentHits.size();
    sentHits[slot] = {eliteHash(u32(stamp) + nextSentHit) | 1, map, room, type, row, message, now};
}

void ghostEvent(u32 thought, u32 message) {
    if (!gu::inMem1(thought)) return;
    auto it = findGhost(thought);
    if (it == ghosts.end() && relay() && ver::pal()) {
        const u32 actor = rd32(thought + 0x808);
        const u32 map = rd32(VA(0x804D80C8));
        const u32 type = gu::inMem1(actor) ? rd32(actor + 0x3c) : 0;
        if (map >= 9 && map <= 13 && arenaBoss(type) &&
            (type != kBowserBody || arenaStrategy(rd32(thought + 0x800), type, map))) {
            majorGhostSpawn(thought, type);
            it = findGhost(thought);
        }
    }
    if (it == ghosts.end() && relay() && (message == 2 || message == 9 || message == 3)) {
        registerEncounterGhost(thought);
        it = findGhost(thought);
    }
    if (it == ghosts.end()) return;
    auto& ghost = it->second;
    if (!bindGhostActor(ghost, thought)) return;
    // EnThought message 3 finishes the capture and releases the encounter
    // bookkeeping. Message 4 can arrive during the suction sequence.
    if (message == 9 && rd32(thought + 0x950) == 0)
        ghost.lastSuction = std::chrono::steady_clock::now();
    if (message == 2 && !replayingBeam) ghost.lastBeam = std::chrono::steady_clock::now();
    if (message == 3 && !arenaBoss(ghost.type) && !ghost.captured) {
        for (u32 axis = 0; axis < 3; ++axis)
            ghost.position[axis] = rd32(ghost.actor + 0x44 + 4 * axis);
        ghost.hp = 0;
        ghost.captured = true;
    }
}

// PAL's EnThought capture-completion path calls this routine for its
// item drop. Delay just that call so the relay can choose one recipient.
HLE(fn_800E83A0__14unkEnCharacterFv) {
    const u32 thought = c.r[3];
    if (relay() && gu::inMem1(thought)) {
        if (thought == completingRemoteThought) return;
        const auto it = findGhost(thought);
        if (it != ghosts.end() && !it->second.localTest && it->second.captured && it->second.thought == thought) {
            if (!it->second.rewardDelivered) it->second.rewardRequested = true;
            return;
        }
    }
    callOriginal(c, "fn_800E83A0__14unkEnCharacterFv");
}

thread_local bool drawingRemote = false;
thread_local u32 drawingElite = 0;
u32 remoteColor() { return peerColor; }
bool remoteModel(u32 model) {
    if (!livePeer) return false;
    const u32 actor = coop::cachedPlayer(1);
    const bool match = actor && rd32(actor + 4) == model;
    if (match) {
        static bool logged = false;
        if (!logged) log("[online] using remote costume for model %08x, RGB %06x", model, peerColor);
        logged = true;
    }
    return match;
}
void pad(PADStatus* pads) {
    if (!relay()) return;
    localPad = pads[0].err == PAD_ERR_NONE ? pads[0] : PADStatus{};
#ifdef _WIN32
    if (localDowned()) pads[0] = PADStatus{};
#endif
    pads[1] = livePeer ? remotePad : PADStatus{};
}
void drawGuideMap(Ctx& c, const char* hook) {
    const bool saved = insideGuideDraw;
    insideGuideDraw = relay();
#ifdef _WIN32
    if (insideGuideDraw) refreshGuidePeer();
#endif
    mirror::drawOnlineGuide(c, hook);
    insideGuideDraw = saved;
}

void guideMapView(u32 viewMatrix) {
    if (!insideGuideDraw || !gu::inMem1(viewMatrix)) return;
    std::lock_guard lock(markerMutex);
    if (!marker.active || std::chrono::steady_clock::now() - marker.time > std::chrono::milliseconds(500)) return;
    const auto now = std::chrono::steady_clock::now();
    marker.guideHeadDrawn = false;
    const bool wasOnGuide = marker.onGuide && now - marker.guideTime < std::chrono::milliseconds(150);
    marker.guideTime = now;
    if (!marker.sameMap || std::abs(marker.height) >= 500) {
        marker.onGuide = false;
        return;
    }
    float view[3]{};
    // The guide map works in tenths of mansion coordinates. Use the same
    // view matrix sent to the map renderer, including mirror transforms.
    for (u32 row = 0; row < 3; ++row) {
        const u32 address = viewMatrix + 16 * row;
        view[row] = gu::rdf(address + 12);
        for (u32 axis = 0; axis < 3; ++axis)
            view[row] += gu::rdf(address + 4 * axis) * (0.1f * marker.world[axis]);
    }
    const bool projected = projectGuidePoint(view, marker.guideX, marker.guideY);
    if (projected && !wasOnGuide)
        log("[online] guide map marker at %.3f, %.3f", marker.guideX, marker.guideY);
    marker.onGuide = projected;
}

bool guideHeadModel(u32 model) {
    if (!insideGuideDraw || !gu::inMem1(model) || ver::jpn()) return false;
    // The guide archive keeps Luigi's head as its second move object.
    const u32 guide = rd32(ver::pal() ? 0x804c59dc : 0x804d830c);
    return gu::inMem1(guide) && model == guide + 0x318;
}

u32 swapGuideHeadMatrices(u32 model) {
    constexpr u32 kMatrixBytes = 0x30, kMaxHeadNodes = 64;
    std::lock_guard lock(markerMutex);
    const auto now = std::chrono::steady_clock::now();
    if (!marker.active || !marker.onGuide || !marker.sameMap || marker.peerCutscene || marker.guideHeadDrawn ||
        now - marker.time >= std::chrono::milliseconds(500) ||
        now - marker.guideTime >= std::chrono::milliseconds(150)) return 0;
    const u32 count = rd32(model + 0x30c);
    const u32 original = rd32(model + 0x128);
    if (!count || count > kMaxHeadNodes || !gu::inMem1(original) ||
        !gu::inMem1(original + count * kMatrixBytes - 1)) return 0;
    static const u32 remote = hleAlloc(kMaxHeadNodes * kMatrixBytes, 32);
    if (!remote) return 0;
    // Copy the native animated head pose. Its matrices use the map's
    // tenth-scale world coordinates, before the mirrored view is applied.
    const u32 localPosition = ver::pal() ? 0x803ba498 : 0x803cd138;
    std::memcpy(hostp(remote), hostp(original), count * kMatrixBytes);
    for (u32 axis = 0; axis < 3; ++axis) {
        const float delta = 0.1f * (marker.world[axis] - gu::rdf(localPosition + 4 * axis));
        if (!std::isfinite(delta)) return 0;
        for (u32 node = 0; node < count; ++node) {
            const u32 translation = remote + node * kMatrixBytes + axis * 0x10 + 0xc;
            gu::wrf(translation, gu::rdf(translation) + delta);
        }
    }
    wr32(model + 0x128, remote);
    marker.guideHeadDrawn = true;
    static bool logged = false;
    if (!logged) {
        logged = true;
        log("[online] guide map drew the partner's Luigi head (%u nodes)", count);
    }
    return original;
}

const char* mansionRoomTitle(u32 id) {
    // The title ID is the low byte of Luigi's packed room, as used by the
    // game's arrival banner. Corridors and stairways can have no title.
    constexpr const char* names[]{
        "Anteroom", "Hidden Room", "Foyer", "Fortune-teller's Room", "Mirror Room", "Laundry Room", nullptr, nullptr,
        "Kitchen", "Dining Room", "Ballroom", "Boneyard", "Billiards Room", "Projection Room", "Storage Room", nullptr,
        "Graveyard", "Washroom", nullptr, nullptr, "Bathroom", "Conservatory", "Recreation Room", "Courtyard",
        "Nursery", "Twins' Room", nullptr, "Sitting Room", "Guest Room", nullptr, nullptr, nullptr,
        nullptr, "Master Bedroom", "Study", "Parlor", "Sealed Room", nullptr, "Wardrobe Room", "Butler's Room",
        nullptr, "Astral Hall", "Washroom", nullptr, nullptr, "Bathroom", "Nana's Room", "Tea Room",
        "Armory", nullptr, "Telephone Room", nullptr, "Safari Room", nullptr, nullptr, "Ceramics Studio",
        "Clockwork Room", "Artist's Studio", nullptr, "Balcony", nullptr, "Cold Storage", nullptr, "Cellar",
        nullptr, nullptr, "Pipe Room", "Breaker Room", nullptr, "Bottom of the Well", "Secret Altar", nullptr,
    };
    return id < std::size(names) ? names[id] : nullptr;
}

void drawMarkers() {
    Marker m;
    { std::lock_guard lock(markerMutex); m = marker; }
    const bool fresh = m.active && std::chrono::steady_clock::now() - m.time <= std::chrono::milliseconds(500);
    if (!fresh && !m.down) return;
    auto* viewport = ImGui::GetMainViewport();
    auto* draw = ImGui::GetForegroundDrawList();
    const float unit = ImGui::GetFontSize();
    if (m.down || m.canRevive || (fresh && m.canJoinMansion)) {
        const char* message = m.down ? "Down! Your partner can revive you." :
                              m.canRevive ? "Hold A to revive your partner." :
                              "Press X to enter the mansion.";
        const ImVec2 size = ImGui::CalcTextSize(message);
        const ImVec2 pos(viewport->GetCenter().x - size.x / 2, viewport->Pos.y + 2 * unit);
        draw->AddRectFilled(ImVec2(pos.x - 6, pos.y - 4),
                            ImVec2(pos.x + size.x + 6, pos.y + size.y + 4), IM_COL32(0,0,0,185), 4);
        draw->AddText(pos, IM_COL32_WHITE, message);
    }
    if (!fresh) return;
    const ImU32 color = IM_COL32(m.rgb >> 16 & 255, m.rgb >> 8 & 255, m.rgb & 255, 255);
    const bool guide = std::chrono::steady_clock::now() - m.guideTime < std::chrono::milliseconds(150);
    if (guide && m.sameMap && m.onGuide && !m.peerCutscene) {
        const ImVec2 point(viewport->Pos.x + m.guideX * viewport->Size.x, viewport->Pos.y + m.guideY * viewport->Size.y);
        if (m.guideHeadDrawn) {
            const ImVec2 size = ImGui::CalcTextSize(m.name);
            const ImVec2 pos(point.x - size.x / 2, point.y + unit * 0.75f);
            draw->AddText(ImVec2(pos.x + 1, pos.y + 1), IM_COL32_BLACK, m.name);
            draw->AddText(pos, IM_COL32_WHITE, m.name);
        } else {
            draw->AddCircleFilled(point, 6, color);
            draw->AddCircle(point, 6, IM_COL32_WHITE);
            draw->AddText(ImVec2(point.x + 8, point.y - unit / 2), IM_COL32_WHITE, m.name);
        }
        return;
    }
    if (guide || !m.sameMap || m.peerCutscene) {
        char location[112];
        const char* area = "Map";
        int count = 0;
        const auto* maps = dev::maps(&count);
        for (int i = 0; i < count; ++i)
            if (u32(maps[i].no) == m.map) area = maps[i].name;
        const int level = std::clamp(int(m.world[1]) / 550, -1, 3);
        constexpr const char* floors[]{"B1", "1F", "2F", "3F", "Roof"};
        const char* floor = m.map == 2 ? floors[level + 1] : "";
        const char* roomTitle = m.map == 2 ? mansionRoomTitle(m.roomTitle) : nullptr;
        const char* state = m.peerCutscene ? " | Cutscene" : "";
        if (roomTitle) std::snprintf(location, sizeof(location), "%s | %s, %s%s", m.name, roomTitle, floor, state);
        else std::snprintf(location, sizeof(location), "%s | %s, room %u %s%s", m.name, area, m.room, floor, state);
        const ImVec2 size = ImGui::CalcTextSize(location);
        const ImVec2 pos(viewport->Pos.x + viewport->Size.x - size.x - unit,
                         viewport->Pos.y + 2.5f * unit);
        draw->AddRectFilled(ImVec2(pos.x - unit, pos.y - 4),
                            ImVec2(pos.x + size.x + 5, pos.y + size.y + 4), IM_COL32(0,0,0,180), 4);
        draw->AddCircleFilled(ImVec2(pos.x - unit / 2, pos.y + size.y / 2), 3, color);
        draw->AddText(pos, IM_COL32_WHITE, location);
        return;
    }
    const ImVec2 center(viewport->Pos.x + viewport->Size.x - 4*unit, viewport->Pos.y + 4*unit);
    const float radius = 2.8f*unit;
    draw->AddCircleFilled(center, radius, IM_COL32(0,0,0,145));
    draw->AddCircleFilled(center, 3, IM_COL32_WHITE);
    const float scale = radius / std::max(1200.f, std::hypot(m.dx, m.dz) * 1.12f);
    ImVec2 dot(center.x + m.dx * scale, center.y + m.dz * scale);
    draw->AddCircleFilled(dot, 5, color);
    if (std::abs(m.height)>200) draw->AddText(ImVec2(dot.x+6,dot.y-unit/2), IM_COL32_WHITE, m.height>0?"+":"-");
    if (m.onScreen) {
        ImVec2 pos(viewport->Pos.x + m.x*viewport->Size.x - ImGui::CalcTextSize(m.name).x/2,
                   viewport->Pos.y + m.y*viewport->Size.y - unit);
        draw->AddText(ImVec2(pos.x+1,pos.y+1),IM_COL32_BLACK,m.name);
        draw->AddText(pos,IM_COL32_WHITE,m.name);
    }
}
bool enabled() {
#ifdef _WIN32
    static const char* value = std::getenv("LM_ONLINE_FAKE");
    static const char* server = std::getenv("LM_ONLINE_SERVER");
    static const bool active = (server && *server) || (value && std::string_view(value) == "1");
    return active;
#else
    return false;
#endif
}

#ifdef _WIN32
namespace {

using Clock = std::chrono::steady_clock;
constexpr u32 kMagic = 0x4c4d5032; // LMP2, followed by sequence, map, room, XYZ, actor yaw, sender milliseconds
constexpr u32 kStop = 0x10, kNoCollision = 0x80, kNoShadow = 0x800, kHide = 0x4000;
constexpr unsigned short kPort = 27621;
constexpr u32 kPeerInCutscene = 0x80;
constexpr u32 kEquipmentBits = 0x0e;
constexpr u32 kGameBoyHorror = 0x08;
constexpr u32 kPeerGameBoyHorror = 0x01; // Wire bit 3 is already used by the element spray.
constexpr u32 kLuigiElement = 0x1184;
constexpr u32 kLuigiElementAmount = 0x1188;
constexpr u32 kElementShift = 4;
constexpr u32 kReviveSupported = 0x400;
constexpr u32 kDowned = 0x800;
constexpr u32 kReviveOffer = 0x1000;
constexpr u32 kSuctionKnown = 0x2000;
constexpr u32 kSuctionActive = 0x4000;
constexpr u32 kNozzleAim = 0x8000;
constexpr u32 kBlowing = 0x8;
constexpr u16 kActionButtons = PAD_TRIGGER_L | PAD_TRIGGER_R | PAD_TRIGGER_Z | PAD_BUTTON_B;
constexpr auto kReviveWindow = std::chrono::seconds(8);
constexpr float kReviveDistance = 350.0f;
constexpr float kPi = 3.14159265359f;
constexpr u32 kNozzleDirection = 0x10fc;
constexpr u32 kRoomLightReport = 0x4c4d5331; // LMS1
constexpr u32 kRoomLightReply = 0x4c4d5431; // LMT1
constexpr u32 kRoomLit = 1, kChestOpened = 2;
constexpr u32 kKeyReport = 0x4c4d4b31; // LMK1
constexpr u32 kKeyReply = 0x4c4d5531; // LMU1
constexpr u32 kBossReport = 0x4c4d4231; // LMB1
constexpr u32 kBossReply = 0x4c4d5631; // LMV1
constexpr u32 kVoiceReport = 0x4c4d564f; // LMVO
constexpr u32 kVoiceReply = 0x4c4d5650; // LMVP
constexpr u32 kElementReport = 0x4c4d4531; // LME1
constexpr u32 kElementReply = 0x4c4d4532; // LME2
constexpr u32 kCandleReport = 0x4c4d4631; // LMF1
constexpr u32 kCandleReply = 0x4c4d4632; // LMF2
bool replayingVoice = false;
constexpr u32 kTreasureReport = 0x4c4d4d31; // LMM1
constexpr u32 kTreasureReply = 0x4c4d4d32; // LMM2
constexpr u32 kDecorReport = 0x4c4d4433; // LMD3
constexpr u32 kDecorReply = 0x4c4d4434; // LMD4
constexpr u32 kDecorMap = 2;
constexpr unsigned kDecorRooms = 128;
using DecorPacket = std::array<u32, 10>;

using FurnitureLoot = std::array<u32, 2>;
enum class DecorAction : u32 { Search, BreakVase, ScriptFinish, ScriptReveal };
using DecorKey = std::pair<u32, DecorAction>;
constexpr u32 kScriptDropOffset = 0x8030615c;
constexpr u32 kFurnitureVisible = 1;
constexpr u32 kIdleFurniture = 0x80027768; // native no-op update


struct FurnitureSearch {
    u32 itemRow{}, claim{}, owner{};
    bool played{};
};
struct DecorRoom {
    std::map<DecorKey, FurnitureSearch> furniture;
    u32 cursor{};
};

bool replayingFurniture = false;
const FurnitureLoot* furnitureRollOverride = nullptr;
struct FurniturePlacement {
    u32 actor{};
    bool vase{};
};
std::map<u32, FurniturePlacement> furnitureActors;
void clearFurnitureActors() { furnitureActors.clear(); }

u32 furnitureItemFlags(Ctx& c, u32 row) {
    // PAL: the per-placement item record selected by the native search routine.
    const u32 table = rd32(c.r[13] + 0x450);
    const u32 record = table + row * 12;
    return gu::inMem1(table) && gu::inMem1(record + 11) ? record + 4 : 0;
}

bool rollFurnitureLoot(Ctx& c, u32 actor, FurnitureLoot& loot) {
    // Roll once, as the game does. Preserve the result for replay because
    // drawing from the furniture's item table can consume random state.
    static const u32 item = hleAlloc(8, 4);
    gu::call(c, GU_SYM("palfn_800EB8F8"), {item, rd32(actor + 0xcc)});
    loot = {rd32(item), rd32(item + 4)};
    return gu::call(c, 0x800ec650, {item}) != 0;
}

using Packet = std::array<u32, 17>;
using TreasurePacket = std::array<u32, 4 + TreasureCounters{}.size()>;
constexpr u32 kTreasureOffset = 0x12f4;
constexpr u32 kTreasureLimit = 0x7fffffff;

using KeyBits = std::array<u32, 8>;
bool luigiVoice(u32 id) { return id >= 0x2800 && id <= 0x28ff; }

// PAL's arena eventinfo invokes the native post-fight event when its flag goes on.
struct BossEvent { u32 map, intro, defeatedFlag; };
constexpr BossEvent kBossEvents[]{{10, 64, 46}, {13, 66, 67}, {11, 72, 81}, {9, 75, 66}};

u32 eventFlagByte(u32 flag) { return VA(0x803D2D40) + 0x659 + flag / 8; }
u32 eventFlagMask(u32 flag) { return 1u << (flag % 8); }

u32 mansionRoom(u32 map, u32 room) {
    if (!ver::pal() || map != 2 || room >= 128) return 0;
    const u32 table = rd32(VA(0x804D8178));
    if (!gu::inMem1(table)) return 0;
    const u32 record = table + room * 0x14c;
    return gu::inMem1(record + 0x14b) ? record : 0;
}

u32 keyInventory(u32 local) {
    if (!ver::pal() || !gu::inMem1(local)) return 0;
    const u32 record = rd32(local + 0x79c);
    if (!gu::inMem1(record) || !gu::inMem1(record + 0x163)) return 0;
    return record + 0x144;
}

bool validChest(u32 strategy, const Chest& chest) {
    return rd32(strategy + 4) == chest.thought && rd32(chest.thought + 0x808) == chest.actor &&
           rd8(strategy + 0x64) == chest.room;
}

void noteChest(u32 strategy, bool opened) {
    if (!relay() || !ver::pal() || rd32(VA(0x804D80C8)) != 2 || !gu::inMem1(strategy)) return;
    const u32 thought = rd32(strategy + 4);
    if (!gu::inMem1(thought)) return;
    const u32 actor = rd32(thought + 0x808);
    if (!gu::inMem1(actor)) return;
    chests.insert_or_assign(strategy, Chest{thought, actor, rd8(strategy + 0x64), opened});
}

u16 encodeAim(u32 local, bool& valid) {
    const float x = gu::rdf(local + kNozzleDirection);
    const float y = gu::rdf(local + kNozzleDirection + 4);
    const float z = gu::rdf(local + kNozzleDirection + 8);
    const float length = std::hypot(x, y, z);
    valid = length > 0.1f && length < 10.0f;
    if (!valid) return 0;
    const u32 yaw = u32(std::lround((std::atan2(x, z) + kPi) * (32 / kPi))) & 63;
    const u32 pitch = u32(std::lround((std::asin(std::clamp(y / length, -1.0f, 1.0f)) + kPi / 2) * (63 / kPi)));
    u32 packed = yaw | (pitch << 6);
    u16 bits = 0;
    for (u32 mask = 1; mask <= 0x8000; mask <<= 1) {
        if (mask & kActionButtons) continue;
        if (packed & 1) bits |= u16(mask);
        packed >>= 1;
    }
    return bits;
}

class Client {
public:
    Client() {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return;
        started_ = true;
        socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in server{};
        server.sin_family = AF_INET;
        server.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (const char* host = std::getenv("LM_ONLINE_SERVER"); host && *host &&
            inet_pton(AF_INET, host, &server.sin_addr) != 1) {
            log("[online] invalid server IPv4 address: %s", host);
            if (socket_ != INVALID_SOCKET) closesocket(socket_);
            socket_ = INVALID_SOCKET;
            return;
        }
        server.sin_port = htons(kPort);
        u_long nonblocking = 1;
        if (socket_ == INVALID_SOCKET ||
            ioctlsocket(socket_, FIONBIO, &nonblocking) != 0 ||
            connect(socket_, reinterpret_cast<const sockaddr*>(&server), sizeof(server)) != 0) {
            log("[online] server socket setup failed (%d)", WSAGetLastError());
            if (socket_ != INVALID_SOCKET) closesocket(socket_);
            socket_ = INVALID_SOCKET;
        }
    }

    ~Client() {
        if (socket_ != INVALID_SOCKET) closesocket(socket_);
        if (started_) WSACleanup();
    }

    bool canShareFurniture(u32 room) const { return room < kDecorRooms && decorEpoch_ != 0; }

    bool furniturePending(u32 room, DecorKey key) const {
        return decorRooms_[room].furniture.contains(key);
    }

    void claimFurniture(u32 room, DecorKey key, u32 itemRow) {
        static u32 ticket = eliteHash(u32(Clock::now().time_since_epoch().count()) ^
                                       u32(GetCurrentProcessId()));
        do { ++ticket; } while (!ticket || ticket == 0xffffffff);
        auto& search = decorRooms_[room].furniture[key];
        search.claim = ticket;
        search.itemRow = itemRow;
    }

    void playFurniture(Ctx& c, u32 room) {
        if (!ver::pal() || room >= kDecorRooms) return;
        auto& furniture = decorRooms_[room].furniture;
        if (furniture.empty()) return;
        for (auto& [key, search] : furniture) {
            const auto [row, action] = key;
            if (!search.owner) continue;
            const auto placement = furnitureActors.find(row);
            if (placement == furnitureActors.end()) continue;
            const u32 actor = placement->second.actor;
            if (action == DecorAction::BreakVase && !placement->second.vase) continue;
            const u32 itemFlags = furnitureItemFlags(c, row);
            if (!itemFlags || rd32(itemFlags - 4) != actor || rd8(actor + 0x40) != room) continue;
            const bool scripted = action == DecorAction::ScriptFinish || action == DecorAction::ScriptReveal;
            // Both native callbacks use the same event-driven prop. The flag
            // identifies the variant which has a scripted item reveal.
            if (scripted && (rd32(actor + 0x30) != 0x80038194 || rd32(actor + 0x94) != 0x37)) continue;
            const u32 flags = rd32(actor + 0x8c);
            if (!search.played) {
                search.played = true;
                const bool local = search.owner == search.claim;
                wr32(actor + 0x8c, local ? flags & ~1u : flags | 1);
                FurnitureLoot loot{};
                if (local) {
                    // Resolve the current mansion's item table after any room or map reload.
                    loot = {search.itemRow == u32(-1) ? 0u : gu::call(c, 0x800bd368, {0x80354f00}),
                            search.itemRow};
                    if (!loot[0] && search.itemRow != u32(-1)) {
                        search.played = false;
                        continue;
                    }
                    furnitureRollOverride = &loot;
                }
                replayingFurniture = true;
                gu::call(c, GU_SYM("palfn_80032A04"), {actor, 1, scripted ? kScriptDropOffset : 0u});
                furnitureRollOverride = nullptr;
                replayingFurniture = false;
                const u32 model = rd32(actor + 0x70);
                if (!local && action != DecorAction::BreakVase && !rd8(actor + 0x38) && gu::inMem1(model) &&
                    gu::inMem1(rd32(model + 0x70))) {
                    gu::call(c, 0x80027874, {actor, 1}); // native action animation
                }
                if (action == DecorAction::BreakVase) {
                    wr32(actor + 0x3c, rd32(actor + 0x3c) & ~kFurnitureVisible);
                    log("[online] vase broken room %u row %u visible %u (%s)", room, row,
                        rd32(actor + 0x3c) & kFurnitureVisible, local ? "loot" : "remote");
                } else {
                    log("[online] furniture room %u row %u action %u (%s)", room, row,
                        u32(action), local ? "loot" : "remote");
                }
            }
            if (action == DecorAction::BreakVase) {
                wr32(actor + 0x30, kIdleFurniture);
                wr32(actor + 0x3c, rd32(actor + 0x3c) & ~kFurnitureVisible);
            }
            wr32(actor + 0x8c, rd32(actor + 0x8c) | 1);
            wr32(itemFlags, rd32(itemFlags) | 8);
        }
    }

    void sendDecor(u32 room, DecorKey key, u32 ticket, u32 cursor) {
        const auto [row, action] = key;
        DecorPacket packet{kDecorReport, sequence_, kDecorMap, room, row, ticket, cursor, decorEpoch_, u32(action)};
        for (auto& field : packet) field = htonl(field);
        send(socket_, reinterpret_cast<const char*>(packet.data()), sizeof(packet), 0);
    }

    void receiveDecor(Packet& packet, u32 room) {
        for (size_t i = 0; i < DecorPacket{}.size(); ++i) packet[i] = ntohl(packet[i]);
        if (packet[0] != kDecorReply || packet[2] != kDecorMap || room >= kDecorRooms ||
            packet[3] != room || sequence_ - packet[1] > 15 || packet[4] >= 65536 || !packet[7] ||
            packet[8] > u32(DecorAction::ScriptReveal))
            return;
        if (decorEpoch_ && sequence_ - packet[1] > sequence_ - lastDecorSequence_) return;
        if (decorEpoch_ != packet[7]) {
            decorEpoch_ = packet[7];
            decorRooms_ = {};
        }
        lastDecorSequence_ = packet[1];
        auto& decor = decorRooms_[room];
        if (packet[5] && packet[6] == decor.cursor) {
            decor.furniture[{packet[4], DecorAction(packet[8])}].owner = packet[5];
            ++decor.cursor;
        }
    }

    void recordTreasure(const TreasureCounters& before, const TreasureCounters& after) {
        if (!treasureEpoch_) return;
        for (size_t i = 0; i < before.size(); ++i)
            if (after[i] > before[i])
                earnedTreasure_[i] = u32(std::min<u64>(kTreasureLimit, u64(earnedTreasure_[i]) + after[i] - before[i]));
    }

    void sendTreasure() {
        static const u64 identity = u64(std::chrono::system_clock::now().time_since_epoch().count()) ^
                                    (u64(GetCurrentProcessId()) << 32);
        TreasurePacket packet{kTreasureReport, sequence_, u32(identity >> 32), u32(identity)};
        std::copy(earnedTreasure_.begin(), earnedTreasure_.end(), packet.begin() + 4);
        for (auto& word : packet) word = htonl(word);
        send(socket_, reinterpret_cast<const char*>(packet.data()), sizeof(packet), 0);
    }

    void receiveTreasure(const Packet& wire) {
        const u32 sequence = ntohl(wire[1]);
        if (ntohl(wire[0]) != kTreasureReply || sequence_ - sequence > 15 ||
            (treasureEpoch_ && s32(sequence - lastTreasureReply_) <= 0)) return;
        const u64 epoch = (u64(ntohl(wire[2])) << 32) | ntohl(wire[3]);
        if (!epoch) return;
        if (treasureEpoch_ != epoch) appliedTreasure_ = {};
        treasureEpoch_ = epoch;
        lastTreasureReply_ = sequence;
        for (size_t i = 0; i < sharedTreasure_.size(); ++i)
            sharedTreasure_[i] = std::min(u32(ntohl(wire[i + 4])), kTreasureLimit);
    }

    void applyTreasure(u32 actor) {
        for (size_t i = 0; i < sharedTreasure_.size(); ++i) {
            if (sharedTreasure_[i] <= appliedTreasure_[i]) continue;
            const u32 delta = sharedTreasure_[i] - appliedTreasure_[i];
            const u32 field = actor + kTreasureOffset + u32(i) * 4;
            const u32 limit = i < 2 ? kTreasureLimit : i < 9 ? 255u : 65535u;
            wr32(field, u32(std::min<u64>(limit, u64(rd32(field)) + delta)));
            appliedTreasure_[i] = sharedTreasure_[i];
            if (std::getenv("LM_ONLINE_TRACE_TREASURE"))
                log("[online] shared treasure applied: slot %u, gain %u, total %u",
                    unsigned(i), delta, rd32(field));
        }
    }

    void sendMotion(u32 map, u32 room, u32 identity, u32 actor) {
        const u32 slot = rd32(actor + 0xc8), frame = rd32(actor + 0xd0);
        const float time = std::bit_cast<float>(frame);
        const bool validMotion = slot < 160 && time >= 0.0f && time <= 2048.0f;
        std::array<u32, 10> motion{0x4c4d4133, sequence_, map, room, identity,
                                  validMotion ? slot : kNoMotion, validMotion ? frame : 0u};
        for (size_t axis = 0; axis < kActorRotationFields.size(); ++axis)
            motion[7 + axis] = rd16(actor + kActorRotationFields[axis]);
        for (auto& word : motion) word = htonl(word);
        send(socket_, reinterpret_cast<const char*>(motion.data()), sizeof(motion), 0);
    }

    void receiveMotion(Packet& packet, u32 map, u32 room, Clock::time_point now, bool oriented) {
        for (int word = 0; word < (oriented ? 10 : 7); ++word) packet[word] = ntohl(packet[word]);
        const float frame = std::bit_cast<float>(packet[6]);
        if (packet[0] != (oriented ? 0x4c4d4134u : 0x4c4d4132u) || packet[2] != map || packet[3] != room ||
            sequence_ - packet[1] > 15 || (packet[4] >> 16) >= 0x29c8 / 0x1c ||
            (packet[5] >= 160 && !(oriented && packet[5] == kNoMotion)) ||
            !(frame >= 0.0f && frame <= 2048.0f)) return;
        if (oriented && (packet[7] > 0xffff || packet[8] > 0xffff || packet[9] > 0xffff)) return;
        if (remoteMotions.size() >= 512 && !remoteMotions.contains(packet[4])) return;
        auto& motion = remoteMotions[packet[4]];
        if (motion.map == map && motion.room == room && now - motion.time < std::chrono::seconds(1) &&
            s32(packet[1] - motion.sequence) < 0) return;
        motion = {map, room, packet[5], packet[6], packet[1], now,
                  {u16(packet[7]), u16(packet[8]), u16(packet[9])}, oriented};
    }

    bool update(u32 map, u32 local, bool advertise = true) {
        if (socket_ == INVALID_SOCKET) return false;
        const auto now = Clock::now();
        if (now - lastSend_ >= std::chrono::milliseconds(30)) {
            if (now - lastSend_ >= std::chrono::seconds(5)) {
                sharedKeys_ = sharedSpentKeys_ = appliedSpentKeys_ = {};
                defeatedBosses_ = 0;
            }
            lastSend_ = now;
            Packet packet{kMagic, ++sequence_, map, rd8(local + 0xB4),
                          rd32(local + 0x44), rd32(local + 0x48), rd32(local + 0x4C), rd32(local + 0x88),
                          u32(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count())};
            if (relay()) {
                packet[0] = 0x4c4d5037;
                static const std::string_view name = std::getenv("LM_ONLINE_NAME") ? std::getenv("LM_ONLINE_NAME") : "Luigi";
                for (size_t i=0; i<std::min<size_t>(16,name.size()); ++i)
                    packet[9+i/4] |= u32(u8(name[i])) << (24-8*(i%4));
                const auto& outfit = port::settings().sillyLuigi;
                packet[13] = outfit.colorOn[port::kSillyHat] ? outfit.colorRgb[port::kSillyHat] : 0x1000000;
                packet[14] = (u32(localPad.button & kActionButtons) << 16) |
                             (u32(u8(localPad.stickX)) << 8) | u8(localPad.stickY);
                packet[15] = (u32(u8(localPad.substickX)) << 24) | (u32(u8(localPad.substickY)) << 16) |
                             (u32(localPad.triggerLeft) << 8) | localPad.triggerRight;
                // Include the placement settings so mismatched rooms cannot share row IDs.
                const u32 equipment = rd16(local + 0x792);
                packet[16] = (equipment & (kEquipmentBits & ~kGameBoyHorror)) | (u32(smallGhostCount() - 1) << 8);
                if (equipment & kGameBoyHorror) packet[16] |= kPeerGameBoyHorror;
                const u32 mode = rd32(local + 0x1180);
                const u32 element = mode == 6 ? 1u : rd32(local + kLuigiElement);
                if (element >= 1 && element <= 4) packet[16] |= element << kElementShift;
                const bool blowing = (mode >= 2 && mode <= 4) || mode == 6;
                if (blowing) packet[16] |= kBlowing;
                else if (mode == 1 || gu::inMem1(rd32(local + 0x80C + 0xA8))) packet[16] |= kSuctionActive;
                if (!advertise) packet[16] |= kPeerInCutscene;
                packet[16] |= kReviveSupported | kSuctionKnown;
                bool aimValid = false;
                if (ver::pal() && (packet[16] & (kSuctionActive | kBlowing)))
                    packet[14] |= u32(encodeAim(local, aimValid)) << 16;
                if (aimValid) packet[16] |= kNozzleAim;
                const bool down = downSince_ != Clock::time_point{};
                if (down) {
                    packet[16] = (packet[16] & ~(kNozzleAim | kSuctionActive | kBlowing)) |
                                 kDowned | (downToken_ << 16);
                    packet[14] = packet[15] = 0;
                }
                else if (canReachPeer(map, local, now) && (latest_[16] & kDowned) &&
                         (localPad.button & PAD_BUTTON_A))
                    packet[16] |= kReviveOffer | (latest_[16] & 0xffff0000u);
                else {
                    if (introMap_ == map && now - introTime_ < std::chrono::seconds(2))
                        packet[16] |= introEvent_ << 16;
                    if (map == 2) packet[16] |= u32(rd8(local + 0xb7)) << 24;
                }
            }
            const u32 room = packet[3];
            for (auto& field : packet) field = htonl(field);
            send(socket_, reinterpret_cast<const char*>(packet.data()), relay() ? sizeof(packet) : 36, 0);
            if (relay()) {
                if (ver::pal()) {
                    sendMotion(map, room, 0, local);
                    if (map == 2 && sequence_ % 4 == 0) sendTreasure();
                }
                if (advertise && ver::pal() && map == kDecorMap && room < kDecorRooms) {
                    const auto& decor = decorRooms_[room];
                    for (const auto& [key, search] : decor.furniture)
                        if (search.claim && !search.owner)
                            sendDecor(room, key, search.claim, decor.cursor);
                    sendDecor(room, {}, 0, decor.cursor);
                }
                if (advertise) for (const auto& hit : sentHits) {
                    if (!hit.ticket || hit.map != map || hit.room != room ||
                        now - hit.time >= std::chrono::milliseconds(150)) continue;
                    std::array<u32, 8> effect{kElementReport, sequence_, map, room,
                                              hit.ticket, hit.type, hit.row, hit.message};
                    for (auto& field : effect) field = htonl(field);
                    send(socket_, reinterpret_cast<const char*>(effect.data()), sizeof(effect), 0);
                }
                if (advertise) for (const auto& candle : sentCandles) {
                    if (!candle.ticket || candle.map != map || candle.room != room ||
                        now - candle.time >= std::chrono::milliseconds(150)) continue;
                    std::array<u32, 9> event{kCandleReport, sequence_, map, room, candle.ticket, candle.state,
                                             candle.position[0], candle.position[1], candle.position[2]};
                    for (auto& field : event) field = htonl(field);
                    send(socket_, reinterpret_cast<const char*>(event.data()), sizeof(event), 0);
                }
                if (advertise && outgoingVoiceMap_ == map && outgoingVoiceRoom_ == room &&
                    now - outgoingVoiceTime_ < std::chrono::milliseconds(240)) {
                    std::array<u32, 6> voice{kVoiceReport, sequence_, map, room, outgoingVoiceTicket_, outgoingVoice_};
                    for (auto& field : voice) field = htonl(field);
                    send(socket_, reinterpret_cast<const char*>(voice.data()), sizeof(voice), 0);
                }
                for (auto& [key, ghost] : ghosts) {
                    if (ghost.acknowledged || ghost.localTest) continue;
                    if (!ghost.captured && !bindGhostActor(ghost, ghostThought(key, ghost))) continue;
                    if (!ghost.actor || ghost.room != room) continue;
                    u32 combat = (ghost.captured ? kCaptured : 0) | (ghost.major ? kMajor : 0);
                    if (!ghost.captured) {
                        const u32 hp = rd16(ghost.actor + 0xfc);
                        const u32 actorFlags = rd32(ghost.actor + 0x40);
                        if (!ghost.major && hp >= 100) continue;
                        const bool pulledLocally = now - ghost.lastSuction < std::chrono::milliseconds(140);
                        if ((actorFlags & 0x6000) && !(ghost.replicaPool && pulledLocally)) {
                            // A hidden replica polls the real encounter instead
                            // of publishing its local entrance or idle state.
                            if (ghost.major) continue;
                            const u32 status = ghost.replicaPool || !ghost.published ? kGhostOwner : kDormant;
                            std::array<u32, 11> report{kGhostReport, sequence_, map, room, ghost.type,
                                ghost.row, 0, status};
                            for (auto& word : report) word = htonl(word);
                            send(socket_, reinterpret_cast<const char*>(report.data()), sizeof(report), 0);
                            continue;
                        }
                        ghost.hp = hp;
                        ghost.published = true;
                        if (now - ghost.lastSuction < std::chrono::milliseconds(140)) combat |= kSuction;
                        if (now - ghost.lastBeam < std::chrono::milliseconds(100)) combat |= kBeam;
                        const u32 phase = ghostPhase(ghost.thought);
                        combat |= phase << 16;
                        const u32 strategy = rd32(ghost.thought + 0x800);
                        const auto* boss = arenaStrategy(strategy, ghost.type, map);
                        if (boss && phase <= boss->maxPhase) {
                            u32 remaining = 0;
                            if (ghost.type == kChaunceyType) {
                                const bool afterVolley = ghost.bossPreviousPhase == kVolley &&
                                    (phase == kVolleyRecovery || phase == kAfterVolley);
                                remaining = phase == kVolley ? std::min(rd32(strategy + 0x1f4), 5u)
                                    : afterVolley ? ghost.bossVolleyRemaining : 0u;
                            } else if (ghost.type == kBowserBody) {
                                if (phase == 19) remaining = std::min(rd32(strategy + 0x22c), 3u);
                                else if (ghost.bossPreviousPhase == 19) remaining = ghost.bossVolleyRemaining;
                            }
                            combat |= kArenaAttack | (u32(ghost.bossPreviousPhase) << 25) |
                                (u32(ghost.bossRevision) << 11) | (remaining << 8);
                        } else {
                            const u32 alpha = rd8(ghost.actor + 0xe3);
                            if (alpha) combat |= kVisibleBody | (alpha << 8);
                        }
                        if (rd32(ghost.thought + 0x950) == 1) combat |= kTargetsPartner;
                        for (int i = 0; i < 3; ++i) ghost.position[i] = rd32(ghost.actor + 0x44 + 4*i);
                    }
                    if (ghost.replicaPool) combat |= kReplicaReport;
                    std::array<u32, 11> state{kGhostReport, sequence_, map, ghost.room, ghost.type, ghost.row,
                        ghost.hp, combat, ghost.position[0], ghost.position[1], ghost.position[2]};
                    for (auto& word : state) word = htonl(word);
                    send(socket_, reinterpret_cast<const char*>(state.data()), sizeof(state), 0);
                    if (ver::pal() && !ghost.captured && !(ghost.remoteStateTime != Clock::time_point{} &&
                            now - ghost.remoteStateTime < std::chrono::milliseconds(240)))
                        sendMotion(map, room, (ghost.type << 16) | ghost.row, ghost.actor);
                }
                if (advertise && map == 2) {
                    if (room != queriedGhostRoom_) {
                        queriedGhostRoom_ = room;
                        nextGhostQuery_ = 8;
                    }
                    if (sequence_ % 4 == 0) {
                        constexpr u32 kGhostRoomQuery = 0x4c4d4751; // LMGQ
                        const bool firstPage = (sequence_ % 8) == 0;
                        std::array<u32, 11> query{kGhostRoomQuery, sequence_, map, room, firstPage ? 0u : nextGhostQuery_};
                        if (!firstPage) nextGhostQuery_ = nextGhostQuery_ < 64 ? nextGhostQuery_ + 8 : 8;
                        for (auto& word : query) word = htonl(word);
                        send(socket_, reinterpret_cast<const char*>(query.data()), sizeof(query), 0);
                    }
                    for (const auto& [row, generator] : ghostGenerators) {
                        if (generator.room != room || rd32(generator.strategy + 8) != generator.actor ||
                            rd32(generator.actor + 0x80c) != row || rd32(generator.actor + 0x814) != generator.type) continue;
                        const u32 ordinal = rd32(generator.actor + 0x860);
                        if (ordinal >= 128) continue;
                        std::array<u32, 11> lookup{kGhostReport, sequence_, map, room, generator.type,
                            kGeneratedRow | (row << 7) | ordinal, 0, kGhostOwner};
                        for (auto& word : lookup) word = htonl(word);
                        send(socket_, reinterpret_cast<const char*>(lookup.data()), sizeof(lookup), 0);
                    }
                }
                if (const u32 record = mansionRoom(map, room); record) {
                    u32 flags = (rd8(record + 6) & 0x80) ? kRoomLit : 0;
                    for (const auto& [strategy, chest] : chests)
                        if (chest.room == room && chest.opened && validChest(strategy, chest)) flags |= kChestOpened;
                    std::array<u32, 5> progress{kRoomLightReport, sequence_, map, room,
                                                flags};
                    for (auto& word : progress) word = htonl(word);
                    send(socket_, reinterpret_cast<const char*>(progress.data()), sizeof(progress), 0);
                }
                if (const u32 inventory = keyInventory(local); map == 2 && advertise && inventory) {
                    const u32 chunk = sequence_ % 2;
                    std::array<u32, 12> keys{kKeyReport, sequence_, map, chunk};
                    for (u32 word = 0; word < 4; ++word) {
                        keys[word + 4] = rd32(inventory + 16 * chunk + 4 * word);
                        keys[word + 8] = spentKeys_[4 * chunk + word];
                    }
                    for (auto& word : keys) word = htonl(word);
                    send(socket_, reinterpret_cast<const char*>(keys.data()), sizeof(keys), 0);
                }
                if (ver::pal()) {
                    u32 defeated = 0;
                    for (u32 i = 0; i < std::size(kBossEvents); ++i) {
                        const u32 flag = kBossEvents[i].defeatedFlag;
                        if (rd8(eventFlagByte(flag)) & eventFlagMask(flag)) defeated |= 1u << i;
                    }
                    std::array<u32, 4> bosses{kBossReport, sequence_, map, defeated};
                    for (auto& word : bosses) word = htonl(word);
                    send(socket_, reinterpret_cast<const char*>(bosses.data()), sizeof(bosses), 0);
                }
            }
        }

        for (int i = 0; i < 64; ++i) {
            Packet packet{};
            const int size = recv(socket_, reinterpret_cast<char*>(packet.data()), sizeof(packet), 0);
            if (size == SOCKET_ERROR) {
                if (WSAGetLastError() == WSAEMSGSIZE) continue;
                break;
            }
            if (relay() && size == sizeof(TreasurePacket)) {
                if (ver::pal()) receiveTreasure(packet);
                continue;
            }
            if (relay() && ver::pal() && (size == 28 || (size == 40 && ntohl(packet[0]) == 0x4c4d4134))) {
                receiveMotion(packet, map, rd8(local + 0xb4), now, size == 40);
                continue;
            }
            if (relay() && size == sizeof(DecorPacket)) {
                if (advertise && ver::pal() && map == kDecorMap)
                    receiveDecor(packet, rd8(local + 0xb4));
                continue;
            }
            if (relay() && size == 16) {
                for (int word = 0; word < 4; ++word) packet[word] = ntohl(packet[word]);
                if (packet[0] == kBossReply && packet[2] == map && sequence_ - packet[1] <= 15 && packet[3] < 16)
                    defeatedBosses_ = packet[3];
                continue;
            }
            if (relay() && size == 20) {
                for (int word = 0; word < 5; ++word) packet[word] = ntohl(packet[word]);
                if (packet[0] == kRoomLightReply && packet[2] == map && packet[3] == rd8(local + 0xb4) &&
                    sequence_ - packet[1] <= 15 && packet[4] <= (kRoomLit | kChestOpened)) {
                    sharedRoom_ = packet[3];
                    sharedRoomFlags_ = packet[4];
                    lastRoomReply_ = now;
                }
                continue;
            }
            if (relay() && size == 24) {
                for (int word = 0; word < 6; ++word) packet[word] = ntohl(packet[word]);
                if (advertise && packet[0] == kVoiceReply && packet[2] == map &&
                    packet[3] == rd8(local + 0xb4) && sequence_ - packet[1] <= 12 &&
                    packet[4] && luigiVoice(packet[5]) &&
                    std::find(recentVoiceTickets_.begin(), recentVoiceTickets_.end(), packet[4]) == recentVoiceTickets_.end()) {
                    recentVoiceTickets_[nextVoiceTicket_++ % recentVoiceTickets_.size()] = packet[4];
                    queuedVoice_ = packet[5];
                }
                continue;
            }
            if (relay() && size == 32) {
                for (int word = 0; word < 8; ++word) packet[word] = ntohl(packet[word]);
                if (advertise && packet[0] == kElementReply && packet[2] == map &&
                    packet[3] == rd8(local + 0xb4) && sequence_ - packet[1] <= 12 &&
                    packet[4] && packet[5] < 0x29c8 / 0x1c && packet[6] < 65536 &&
                    packet[7] >= 13 && packet[7] <= 18 &&
                    std::none_of(receivedHits.begin(), receivedHits.end(),
                                 [&](const ElementHit& hit) { return hit.ticket == packet[4]; })) {
                    receivedHits[nextReceivedHit++ % receivedHits.size()] =
                        {packet[4], map, packet[3], packet[5], packet[6], packet[7], now};
                }
                continue;
            }
            if (relay() && size == 36) {
                for (int word = 0; word < 9; ++word) packet[word] = ntohl(packet[word]);
                if (advertise && packet[0] == kCandleReply && packet[2] == map &&
                    packet[3] == rd8(local + 0xb4) && sequence_ - packet[1] <= 12 &&
                    packet[4] && (packet[5] == 1 || packet[5] == 4) &&
                    std::none_of(receivedCandles.begin(), receivedCandles.end(),
                                 [&](const CandleChange& candle) { return candle.ticket == packet[4]; })) {
                    receivedCandles[nextReceivedCandle++ % receivedCandles.size()] =
                        {packet[4], map, packet[3], packet[5], {packet[6], packet[7], packet[8]}, now};
                }
                continue;
            }
            if (relay() && size == 48) {
                for (int word = 0; word < 12; ++word) packet[word] = ntohl(packet[word]);
                if (packet[0] == kKeyReply && packet[2] == 2 && map == 2 &&
                    sequence_ - packet[1] <= 15 && packet[3] < 2) {
                    for (u32 word = 0; word < 4; ++word) {
                        const u32 i = packet[3] * 4 + word;
                        sharedSpentKeys_[i] |= packet[word + 8];
                        sharedKeys_[i] = (sharedKeys_[i] | packet[word + 4]) & ~sharedSpentKeys_[i];
                    }
                }
                continue;
            }
            if (relay() && size == 44) {
                for (int i = 0; i < 11; ++i) packet[i] = ntohl(packet[i]);
                if (packet[0] != kGhostReply || packet[2] != map || packet[3] != rd8(local + 0xb4) ||
                    sequence_ - packet[1] > 15 || packet[6] > 32767 ||
                    (packet[7] & ~(kCombatBits | kCaptured | kGhostOwner | kCaptureReward | kCooperativePull | kBossAttackMask))) continue;
                bool finite = true;
                for (int i = 8; i < 11; ++i) finite &= std::abs(std::bit_cast<float>(packet[i])) <= 1e6f;
                if (!finite) continue;
                if (map == 2 && packet[5] >= kScriptedRow && packet[5] < kGeneratedRow &&
                    packet[4] > 1 && packet[4] < 0x29c8 / 0x1c && packet[6] < 100 &&
                    !(packet[7] & (kMajor | kGhostOwner)) && scriptedSnapshots.size() < 256)
                    scriptedSnapshots.insert_or_assign({packet[3], packet[4], packet[5]}, ScriptedGhostSnapshot{
                        packet[3], packet[4], packet[5], packet[6], packet[7],
                        {packet[8], packet[9], packet[10]}, now});
                if (map == 2 && (packet[5] & kGeneratedRow) && !(packet[7] & (kGhostOwner | kMajor | kDormant))) {
                    const u32 row = (packet[5] & 0x7fff) >> 7;
                    const auto entry = ghostGenerators.find(row);
                    if (entry != ghostGenerators.end() && entry->second.room == packet[3] &&
                        entry->second.type == packet[4] && rd32(entry->second.actor + 0x860) == (packet[5] & 127) &&
                        pendingSpawns.size() < 64)
                        pendingSpawns.push_back({packet[3], packet[4], packet[5]});
                }
                for (auto& [key, g] : ghosts) {
                    if (g.localTest || g.type != packet[4] || g.row != packet[5] || g.room != packet[3] ||
                        !g.actor || g.major != !!(packet[7] & kMajor) ||
                        (g.lastReply && s32(packet[1] - g.lastReply) <= 0)) continue;
                    g.lastReply = packet[1];
                    if (g.captured) {
                        g.acknowledged = (packet[7] & kCaptured) != 0;
                        g.rewardGranted = (packet[7] & kCaptureReward) != 0;
                        continue;
                    }
                    if (ghostThought(key, g) != g.thought || rd32(g.thought + 0x808) != g.actor) continue;
                    const bool owner = (packet[7] & kGhostOwner) != 0;
                    const bool samePhase = ghostPhase(g.thought) == ((packet[7] >> 16) & 255);
                    if (!g.major || samePhase) {
                        // Native portrait/boss death must run through the local damage path.
                        const u32 hp = std::min(std::max(1u, packet[6]), rd16(g.actor + 0xfc));
                        wr16(g.actor + 0xfc, hp);
                        wr32(g.thought + 0x89c, hp);
                    }
                    g.remoteStateTime = owner ? Clock::time_point{} : now;
                    if (owner && (packet[7] & kArenaAttack)) g.bossAppliedRevision = 0xff;
                    g.remoteCombat = packet[7];
                    if (!owner && (packet[7] & kSuction) && !g.tracedPull && std::getenv("LM_ONLINE_TRACE_GHOSTS")) {
                        g.tracedPull = true;
                        log("[online] remote Poltergust pulls ghost type %u room %u row %u HP %u",
                            g.type, g.room, g.row, packet[6]);
                    }
                    g.lastCombatReply = now;
                    g.remoteBeamTime = (packet[7] & kBeam) ? now : Clock::time_point{};
                    if (!owner && (!g.major || samePhase) && (g.major || !(packet[7] & kDormant))) {
                        for (u32 axis = 0; axis < 3; ++axis) {
                            const u32 offset = axis * 4;
                            g.remotePosition[axis] = packet[8 + axis];
                            wr32(g.actor + 0x44 + offset, packet[8 + axis]);
                            wr32(g.actor + 0x50 + offset, packet[8 + axis]);
                            wr32(g.actor + 0x5c + offset, packet[8 + axis]);
                        }
                        if (!g.tracedSync && std::getenv("LM_ONLINE_TRACE_GHOSTS")) {
                            g.tracedSync = true;
                            log("[online] applied peer ghost position: room %u row %u HP %u",
                                g.room, g.row, packet[6]);
                        }
                    }
                    if (!owner && (!g.major || samePhase) && lastReceive_ != Clock::time_point{} &&
                        now - lastReceive_ < std::chrono::milliseconds(500) && latest_[2] == map &&
                        latest_[3] == g.room && now - g.lastSuction >= std::chrono::milliseconds(140) &&
                        rd32(g.thought + 0x950) <= 1)
                        wr32(g.thought + 0x950, (packet[7] & kSuction) ? 1u :
                             (packet[7] & kTargetsPartner) ? 0u : 1u);
                    if (!arenaBoss(g.type) && (packet[7] & kCaptured)) g.pendingFinish = true;
                }
                continue;
            }
            if (size != (relay() ? int(sizeof(packet)) : 36)) continue;
            for (auto& field : packet) field = ntohl(field);
            if (packet[0] != (relay() ? 0x4c4d5037u : kMagic) || packet[3] > 255) continue;
            const u32 age = sequence_ - packet[1];
            if (age > 15 || (now - lastReceive_ < std::chrono::milliseconds(500) &&
                             latest_[2] == packet[2] && latest_[3] == packet[3] &&
                             sequence_ - latest_[1] <= age)) continue;
            bool valid = true;
            for (int axis = 4; axis < 7; ++axis)
                valid &= std::abs(std::bit_cast<float>(packet[axis])) <= 1000000.0f;
            if (!valid) continue;
            if (latest_[2] != packet[2] || latest_[3] != packet[3] || now - lastReceive_ >= std::chrono::milliseconds(500))
                track_.reset();
            PoseSample state{};
            state.sent_ms = packet[8];
            for (int axis = 0; axis < 3; ++axis) state.pos[axis] = std::bit_cast<float>(packet[4 + axis]);
            state.rot[0] = packet[7] >> 16;
            state.rot[1] = packet[7] & 0xffff;
            track_.push(std::chrono::duration<double>(now.time_since_epoch()).count(), state);
            if (relay() && (now - lastReceive_ >= std::chrono::milliseconds(500) ||
                            latest_[2] != packet[2] || latest_[3] != packet[3])) {
                log("[online] peer received: local map %u room %u; peer map %u room %u",
                    map, rd8(local + 0xB4), packet[2], packet[3]);
            }
            latest_ = packet;
            lastReceive_ = now;
        }
        PoseSample displayed{};
        const double seconds = std::chrono::duration<double>(now.time_since_epoch()).count();
        if (track_.eval(seconds, lastEval_ ? seconds - lastEval_ : 0.0, displayed)) {
            for (int axis = 0; axis < 3; ++axis) latest_[4 + axis] = std::bit_cast<u32>(displayed.pos[axis]);
            latest_[7] = (u32(displayed.rot[0]) << 16) | u32(displayed.rot[1]);
        }
        lastEval_ = seconds;
        if (relay()) {
            Marker m{};
            m.active = now-lastReceive_ < std::chrono::milliseconds(500);
            m.map = latest_[2];
            m.room = latest_[3];
            m.peerCutscene = (latest_[16] & kPeerInCutscene) != 0;
            m.canJoinMansion = advertise && map == 1 && m.active && m.map == 2 && !m.peerCutscene;
            const bool joinPressed = (localPad.button & PAD_BUTTON_X) != 0;
            if (m.canJoinMansion && joinPressed && !joinHeld_) dev::requestWarp(2, 0, false);
            joinHeld_ = joinPressed;
            if ((latest_[16] & (kReviveSupported | kDowned | kReviveOffer)) == kReviveSupported)
                m.roomTitle = latest_[16] >> 24;
            m.sameMap = m.map == map;
            m.down = downSince_ != Clock::time_point{};
            m.canRevive = advertise && !m.down && canReachPeer(map, local, now) && (latest_[16] & kDowned);
            m.time = lastReceive_;
            peerColor = latest_[13] <= 0xffffff ? latest_[13] : 0x1000000;
            m.rgb = peerColor <= 0xffffff ? peerColor : 0x3ca03c;
            for (int i=0;i<16;++i) {
                const u8 ch = u8(latest_[9+i/4] >> (24-8*(i%4)));
                if (!ch) break;
                m.name[i] = ch >= 32 && ch <= 126 ? char(ch) : '?';
            }
            const float x=std::bit_cast<float>(latest_[4]), y=std::bit_cast<float>(latest_[5]), z=std::bit_cast<float>(latest_[6]);
            m.world = {x, y, z};
            m.dx=x-gu::rdf(local+0x44); m.dz=z-gu::rdf(local+0x4c); m.height=y-gu::rdf(local+0x48);
            const u32 matrix=VA(0x803A3C98)+0x258;
            auto clip=[&](u32 row) {
                const u32 a=matrix+16*row;
                return gu::rdf(a)*x+gu::rdf(a+4)*(y+112)+gu::rdf(a+8)*z+gu::rdf(a+12);
            };
            const float w=clip(3);
            if(w>1 && m.sameMap && !(latest_[16] & kPeerInCutscene) && m.room==rd8(local+0xB4)) {
                const float fov=gu::rdf(VA(0x803A3820)+0x90)*0.017453293f;
                const float ratio=ws::adjusting() && fov>0 ? ws::fovRatio(1/std::tan(fov/2)) : 1;
                m.x=.5f+.5f*clip(0)/w*ratio*ws::factor(); m.y=.5f-.5f*clip(1)/w*ratio;
                m.onScreen=m.x>=0 && m.x<=1 && m.y>=0 && m.y<=1;
            }
            remotePad.button = u16(latest_[14] >> 16) & kActionButtons;
            remotePad.stickX=s8(latest_[14]>>8); remotePad.stickY=s8(latest_[14]);
            remotePad.substickX=s8(latest_[15]>>24); remotePad.substickY=s8(latest_[15]>>16);
            remotePad.triggerLeft=u8(latest_[15]>>8); remotePad.triggerRight=u8(latest_[15]);
            if (latest_[16] & kSuctionKnown) {
                // A held trigger can be ignored by the native game while Luigi
                // is stunned, changing elements, or finishing a scripted action.
                // Drive the puppet from the nozzle's actual state instead.
                remotePad.button &= u16(~(PAD_TRIGGER_L | PAD_TRIGGER_R));
                remotePad.triggerLeft = 0;
                remotePad.triggerRight = 0;
                if (latest_[16] & kBlowing) {
                    remotePad.button |= PAD_TRIGGER_L;
                    remotePad.triggerLeft = 180;
                }
                if (latest_[16] & kSuctionActive) {
                    remotePad.button |= PAD_TRIGGER_R;
                    remotePad.triggerRight = 180;
                }
            }
            if (!advertise || m.peerCutscene || m.down) remotePad = {};
            std::lock_guard lock(markerMutex);
            m.onGuide = marker.onGuide;
            m.guideHeadDrawn = marker.guideHeadDrawn;
            m.guideX = marker.guideX;
            m.guideY = marker.guideY;
            m.guideTime = marker.guideTime;
            marker = m;
        }
        return now - lastReceive_ < std::chrono::milliseconds(500) &&
               latest_[2] == map && latest_[3] == rd8(local + 0xB4);
    }

    bool peerInCutscene() const { return (latest_[16] & kPeerInCutscene) != 0; }

    bool interceptLethal(u32 map, u32 local, bool advertise) {
        const auto now = Clock::now();
        if (finishingDown_ || !advertise || !canReachPeer(map, local, now) || (latest_[16] & kDowned))
            return false;
        if (downSince_ == Clock::time_point{}) {
            downSince_ = now;
            downActor_ = local;
            const auto time = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
            downToken_ = (u32(time) % 65535) + 1;
            log("[online] player down: waiting for revive");
        }
        return true;
    }

    void updateRevive(Ctx& c, u32 map, u32 local, bool visible) {
        if (downSince_ == Clock::time_point{}) return;
        if (local != downActor_) {
            downSince_ = {};
            return;
        }
        const auto now = Clock::now();
        const bool revived = visible && canReachPeer(map, local, now) && (latest_[16] & kReviveOffer) &&
                             (latest_[16] >> 16) == downToken_;
        if (!revived && visible && now - downSince_ < kReviveWindow) return;
        downSince_ = {};
        finishingDown_ = true;
        const u32 hp = revived ? std::max<u32>(1, rd16(local + 0xffc) / 4) : 0;
        if (const u32 setter = GU_SYM("fn_800B9488")) gu::call(c, setter, {local, hp});
        finishingDown_ = false;
        log("[online] revive %s", revived ? "complete" : "expired");
    }

    bool downed() const { return downSince_ != Clock::time_point{}; }

    void recordVoice(u32 actor, u32 id) {
        const auto now = Clock::now();
        if (now - outgoingVoiceTime_ < std::chrono::milliseconds(150)) return;
        const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        outgoingVoiceTicket_ = u32(millis) | 1;
        outgoingVoice_ = id;
        outgoingVoiceMap_ = rd32(VA(0x804D80C8));
        outgoingVoiceRoom_ = rd8(actor + 0xb4);
        outgoingVoiceTime_ = now;
    }

    void playVoice(Ctx& c, u32 puppet, bool visible) {
        const u32 id = queuedVoice_;
        queuedVoice_ = 0;
        const auto now = Clock::now();
        if (!id || !visible || now - lastPlayedVoice_ < std::chrono::milliseconds(150)) return;
        if (const u32 start = GU_SYM("fn_80189F78")) {
            lastPlayedVoice_ = now;
            replayingVoice = true;
            gu::call(c, start, {id, puppet + 0x44, 0});
            replayingVoice = false;
        }
    }

    void playElementHits(Ctx& c, u32 map, u32 room) const {
        const auto now = Clock::now();
        const u32 dispatch = GU_SYM("fn_800C0F08");
        if (!ver::pal() || !dispatch) return;
        for (auto& hit : receivedHits) {
            if (!hit.message || hit.map != map || hit.room != room ||
                now - hit.time >= std::chrono::milliseconds(150)) continue;
            u32 target = 0;
            for (const auto& [key, ghost] : ghosts) {
                if (ghost.type == hit.type && ghost.row == hit.row && ghost.room == room && !ghost.captured &&
                    ghostThought(key, ghost) == ghost.thought && rd32(ghost.thought + 0x808) == ghost.actor) {
                    target = ghost.thought;
                    break;
                }
            }
            for (const auto& [pool, placement] : placements) {
                if (target) break;
                if (placement.type != hit.type || placement.row != hit.row) continue;
                const u32 thought = rd32(pool);
                if (!gu::inMem1(thought) || rd32(thought + 0x80c) != pool) continue;
                const u32 actor = rd32(thought + 0x808);
                if (gu::inMem1(actor) && rd32(actor + 0x3c) == hit.type && rd8(actor + 0xb4) == room) {
                    target = thought;
                    break;
                }
            }
            if (!target) continue;
            static const u32 event = hleAlloc(0x40, 8);
            if (!event) return;
            std::memset(hostp(event), 0, 0x40);
            wr32(event, hit.message);
            hit.message = 0;
            replayingElement = true;
            gu::call(c, dispatch, {target, event});
            replayingElement = false;
        }
    }

    bool holdBossIntro(u32 map, u32 event) {
        const auto now = Clock::now();
        if (latest_[2] != map || now - lastReceive_ >= std::chrono::milliseconds(500) ||
            !(latest_[16] & kReviveSupported)) return false;
        if (introMap_ != map || introEvent_ != event || now - introTime_ >= std::chrono::seconds(2)) {
            introTime_ = now;
            introMap_ = map;
            introEvent_ = event;
        }
        const bool peerReady = !(latest_[16] & (kDowned | kReviveOffer)) && ((latest_[16] >> 16) & 255) == event;
        return !peerReady && now - introTime_ < std::chrono::milliseconds(600);
    }

    void applyBossProgress(u32 map) const {
        if (!ver::pal()) return;
        for (u32 i = 0; i < std::size(kBossEvents); ++i) {
            const auto& boss = kBossEvents[i];
            if (boss.map != map || !(defeatedBosses_ & (1u << i))) continue;
            const u32 address = eventFlagByte(boss.defeatedFlag);
            const u8 current = rd8(address), mask = u8(eventFlagMask(boss.defeatedFlag));
            if (current & mask) continue;
            wr8(address, current | mask);
            log("[online] native boss result requested in map %u", map);
        }
    }

    void applyAim(u32 actor) const {
        if (peerInCutscene() || !(latest_[16] & kNozzleAim) || latest_[2] != rd32(VA(0x804D80C8)) ||
            latest_[3] != rd8(actor + 0xb4) || Clock::now() - lastReceive_ >= std::chrono::milliseconds(500)) return;
        u32 packed = 0;
        u32 bit = 1;
        const u32 bits = latest_[14] >> 16;
        for (u32 mask = 1; mask <= 0x8000; mask <<= 1) {
            if (mask & kActionButtons) continue;
            if (bits & mask) packed |= bit;
            bit <<= 1;
        }
        const float yaw = float(packed & 63) * (kPi / 32) - kPi;
        const float pitch = float((packed >> 6) & 63) * (kPi / 63) - kPi / 2;
        const float horizontal = std::cos(pitch);
        gu::wrf(actor + kNozzleDirection, std::sin(yaw) * horizontal);
        gu::wrf(actor + kNozzleDirection + 4, std::sin(pitch));
        gu::wrf(actor + kNozzleDirection + 8, std::cos(yaw) * horizontal);
    }

    bool remoteSoundPosition(u32 actor, std::array<u32, 3>& saved) const {
        if (latest_[2] != rd32(VA(0x804D80C8)) || latest_[3] != rd8(actor + 0xb4) ||
            Clock::now() - lastReceive_ >= std::chrono::milliseconds(500)) return false;
        for (u32 axis = 0; axis < 3; ++axis) {
            const u32 field = actor + 0x44 + 4 * axis;
            saved[axis] = rd32(field);
            wr32(field, latest_[4 + axis]);
        }
        return true;
    }

    void keySpent(u32 key) { spentKeys_[key / 32] |= keyMask(key); }

    void applyKeys(Ctx& c, u32 local) {
        // PAL's loaded door count and its logical-key-to-door pair table.
        constexpr u32 kDoorCount = 0x804c58e0;
        constexpr u32 kKeyDoors = 0x80391b10;
        const u32 inventory = keyInventory(local);
        const u32 message = GU_SYM("fn_800AEEA8");
        if (!inventory || !message) return;
        static const u32 data = hleAlloc(0x108, 8);
        if (!data) return;
        for (u32 word = 0; word < sharedKeys_.size(); ++word) {
            const u32 held = rd32(inventory + 4 * word);
            const u32 spent = sharedSpentKeys_[word] & ~appliedSpentKeys_[word];
            const u32 missing = sharedKeys_[word] & ~held;
            if (!(spent | missing)) continue;
            for (u32 entry = 0; entry < 32; ++entry) {
                const u32 key = word * 32 + entry;
                const u32 mask = keyMask(key);
                if (spent & mask) {
                    if (const u32 setLock = GU_SYM("fn_8001B3D4"); setLock && rd16(kDoorCount)) {
                        const u32 pair = kKeyDoors + 2 * key;
                        const u32 count = rd16(kDoorCount);
                        if (rd8(pair) < count && (rd8(pair + 1) == 0xff || rd8(pair + 1) < count))
                            gu::call(c, setLock, {key, 0});
                        appliedSpentKeys_[word] |= mask;
                    }
                    if (held & mask) wr32(inventory + 4 * word, rd32(inventory + 4 * word) & ~mask);
                } else if (missing & mask) {
                    std::memset(hostp(data), 0, 0x108);
                    wr8(data + 0x88, key);
                    gu::call(c, message, {local, 33, data});
                }
            }
        }
    }

    void applyRoomLight(Ctx& c, u32 record, u32 room) const {
        if (!(sharedRoomFlags_ & kRoomLit) || (rd8(record + 6) & 0x80)) return;
        for (const auto& [pool, ghost] : ghosts)
            if (!ghost.major && ghost.room == room && ghost.actor && !ghost.captured && ghostThought(pool, ghost) == ghost.thought) return;
        // The native setter updates the light blend and the mansion's save data,
        // and ignores the request while the blackout is active.
        if (const u32 setter = GU_SYM("fn_80018AEC")) gu::call(c, setter, {record});
    }

    void applyRoomProgress(Ctx& c, u32 map, u32 room) const {
        if (sharedRoom_ != room || Clock::now() - lastRoomReply_ >= std::chrono::milliseconds(500)) return;
        const u32 record = mansionRoom(map, room);
        if (!record) return;
        applyRoomLight(c, record, room);
        if (!(sharedRoomFlags_ & kChestOpened)) return;
        const u32 saveChest = GU_SYM("fn_80018F38");
        const u32 nextState = GU_SYM("setNextState__13EnemyStrategyFUs");
        if (!saveChest || !nextState) return;
        for (auto& [strategy, chest] : chests) {
            if (chest.room != room || chest.opened || !validChest(strategy, chest) || rd8(strategy + 0x32)) continue;
            // Mirror SaEnTakara's restored-open branch. Native state 6 still
            // spawns its special payload (for example a key) when necessary.
            gu::call(c, saveChest, {record});
            wr8(strategy + 0x32, 1);
            wr8(strategy + 0x74, 1);
            const u8 openFrame = rd8(0x804c3dc8);
            wr8(chest.actor + 0xe3, openFrame);
            wr8(chest.actor + 0xe7, openFrame);
            wr32(chest.actor + 0x40, rd32(chest.actor + 0x40) & ~0xc400u);
            gu::call(c, nextState, {strategy, 6});
            chest.opened = true;
        }
    }

    void applyPose(u32 local, u32 puppet) const {
        if (relay()) {
            u32 equipment = latest_[16] & (kEquipmentBits & ~kGameBoyHorror);
            if (latest_[16] & kPeerGameBoyHorror) equipment |= kGameBoyHorror;
            wr16(puppet + 0x792, (rd16(puppet + 0x792) & ~kEquipmentBits) | equipment);
            const u32 element = (latest_[16] >> kElementShift) & 7;
            if (element >= 1 && element <= 4) {
                wr32(puppet + kLuigiElement, element);
                // The puppet's native nozzle selector uses this meter to allow
                // element spray. The remote player still owns the actual meter.
                gu::wrf(puppet + kLuigiElementAmount, element == 1 ? 0.0f : 100.0f);
            }
        }
        // The actor render pass reads the 3x4 world matrix at +8. STOP can
        // leave that matrix stale, so place the body as well as the actor.
        constexpr float kAngleToRadians = 6.28318530718f / 65536.0f;
        const auto turn = s16((latest_[7] >> 16) - rd16(local + 0x88));
        const float cosine = std::cos(turn * kAngleToRadians);
        const float sine = std::sin(turn * kAngleToRadians);
        for (u32 column = 0; column < 12; column += 4) {
            const float x = gu::rdf(local + 0x08 + column);
            const float y = gu::rdf(local + 0x18 + column);
            const float z = gu::rdf(local + 0x28 + column);
            gu::wrf(puppet + 0x08 + column, cosine * x + sine * z);
            gu::wrf(puppet + 0x18 + column, y);
            gu::wrf(puppet + 0x28 + column, -sine * x + cosine * z);
        }
        // Preserve Luigi's render offset from his gameplay position.
        const float dx = gu::rdf(local + 0x14) - gu::rdf(local + 0x44);
        const float dy = gu::rdf(local + 0x24) - gu::rdf(local + 0x48);
        const float dz = gu::rdf(local + 0x34) - gu::rdf(local + 0x4C);
        gu::wrf(puppet + 0x14, std::bit_cast<float>(latest_[4]) + cosine * dx + sine * dz);
        gu::wrf(puppet + 0x24, std::bit_cast<float>(latest_[5]) + dy);
        gu::wrf(puppet + 0x34, std::bit_cast<float>(latest_[6]) - sine * dx + cosine * dz);
        for (u32 axis = 0; axis < 3; ++axis) {
            wr32(puppet + 0x44 + 4 * axis, latest_[4 + axis]);
            wr32(puppet + 0x50 + 4 * axis, latest_[4 + axis]);
            wr32(puppet + 0x5C + 4 * axis, latest_[4 + axis]);
        }
        wr32(puppet + 0x88, latest_[7]);
        wr32(puppet + 0xB4, rd32(local + 0xB4));
    }

private:
    static u32 keyMask(u32 key) { return 1u << (24 - 8 * ((key / 8) % 4) + (key % 8)); }

    bool canReachPeer(u32 map, u32 local, Clock::time_point now) const {
        if (now - lastReceive_ >= std::chrono::milliseconds(500) || latest_[2] != map ||
            latest_[3] != rd8(local + 0xb4) ||
            (latest_[16] & (kReviveSupported | kPeerInCutscene)) != kReviveSupported) return false;
        const float dx = gu::rdf(local + 0x44) - std::bit_cast<float>(latest_[4]);
        const float dy = gu::rdf(local + 0x48) - std::bit_cast<float>(latest_[5]);
        const float dz = gu::rdf(local + 0x4c) - std::bit_cast<float>(latest_[6]);
        return dx * dx + dy * dy + dz * dz <= kReviveDistance * kReviveDistance;
    }

    SOCKET socket_ = INVALID_SOCKET;
    bool started_ = false;
    u32 sequence_ = 0;
    u32 queriedGhostRoom_ = 255, nextGhostQuery_ = 8;
    u64 treasureEpoch_{};
    u32 lastTreasureReply_{};
    TreasureCounters earnedTreasure_{}, sharedTreasure_{}, appliedTreasure_{};
    Clock::time_point lastSend_{};
    Clock::time_point lastReceive_{};
    Clock::time_point lastRoomReply_{};
    u32 sharedRoom_ = 255, sharedRoomFlags_{};
    Clock::time_point downSince_{};
    u32 downActor_{}, downToken_{};
    bool finishingDown_{};
    u32 outgoingVoice_{}, outgoingVoiceMap_{}, outgoingVoiceRoom_{}, outgoingVoiceTicket_{}, queuedVoice_{};
    Clock::time_point outgoingVoiceTime_{}, lastPlayedVoice_{};
    std::array<DecorRoom, kDecorRooms> decorRooms_{};
    u32 decorEpoch_{}, lastDecorSequence_{};
    std::array<u32, 8> recentVoiceTickets_{};
    unsigned nextVoiceTicket_{};
    bool joinHeld_{};
    u32 defeatedBosses_{}, introMap_{}, introEvent_{};
    Clock::time_point introTime_{};
    KeyBits spentKeys_{}, sharedKeys_{}, sharedSpentKeys_{}, appliedSpentKeys_{};
    InterpTrack track_;
    double lastEval_ = 0.0;
    Packet latest_{};
};

void updateGhostTargets(u32 local, u32 puppet, bool together) {
    const auto now = std::chrono::steady_clock::now();
    for (auto& [key, ghost] : ghosts) {
        if (ghost.localTest || !ghost.actor || ghost.captured || ghost.room != rd8(local + 0xb4) ||
            ghostThought(key, ghost) != ghost.thought || rd32(ghost.thought + 0x808) != ghost.actor ||
            rd32(ghost.thought + 0x950) > 1 || now - ghost.remoteStateTime < std::chrono::milliseconds(180)) continue;
        if (!together || now - ghost.lastSuction < std::chrono::milliseconds(140)) {
            wr32(ghost.thought + 0x950, 0);
            continue;
        }
        const auto distance = [&](u32 player) {
            const float dx = gu::rdf(player + 0x44) - gu::rdf(ghost.actor + 0x44);
            const float dz = gu::rdf(player + 0x4c) - gu::rdf(ghost.actor + 0x4c);
            return dx*dx + dz*dz;
        };
        // A small margin keeps a ghost from switching targets as players cross.
        const float localDist = distance(local), remoteDist = distance(puppet);
        if (remoteDist + 2500.0f < localDist) wr32(ghost.thought + 0x950, 1);
        else if (localDist + 2500.0f < remoteDist) wr32(ghost.thought + 0x950, 0);
    }
}

void applySharedBeam(Ctx& c, u32 room) {
    // CharacterEvent 2 uses the game's own stun timer and Heart/HP effects.
    // Avoid reporting the replay as another player's flashlight sample.
    static const u32 event = hleAlloc(0x40, 8);
    if (!event) return;
    std::memset(hostp(event), 0, 0x40);
    wr32(event, 2);
    for (auto& [key, ghost] : ghosts) {
        if (ghost.major || ghost.room != room || ghost.captured ||
            ghostThought(key, ghost) != ghost.thought || !remoteGhostBeam(ghost.thought)) continue;
        replayingBeam = true;
        gu::call(c, GU_SYM("fn_800C0F08"), {ghost.thought, event});
        replayingBeam = false;
    }
}

void bindScriptedSnapshot(Ctx& c, u32 thought, u32 pool, const ScriptedGhostSnapshot& snapshot) {
    const u32 actor = rd32(thought + 0x808);
    const u32 strategy = rd32(thought + 0x800);
    if (!gu::inMem1(actor) || !gu::inMem1(strategy) || rd32(actor + 0x3c) != snapshot.type ||
        rd32(strategy) != 0x8034c764 || rd32(strategy + 4) != thought) {
        if (pool) gu::call(c, 0x800ecef8, {pool});
        return;
    }

    const bool captured = (snapshot.combat & kCaptured) != 0;
    if (!captured) {
        gu::call(c, 0x8006a9f8, {actor}, {std::bit_cast<float>(snapshot.position[0]),
                                          std::bit_cast<float>(snapshot.position[1]),
                                          std::bit_cast<float>(snapshot.position[2])});
        if (rd8(actor + 0xb4) != snapshot.room) {
            if (pool) gu::call(c, 0x800ecef8, {pool});
            return;
        }
        // Keep the factory's entry transition. The first native states set
        // up the movement strategies used by later approach states.
    }
    auto& ghost = ghosts.emplace(thought, SharedGhost{snapshot.type, snapshot.row}).first->second;
    ghost.fixedIdentity = true;
    ghost.replicaPool = pool;
    bindGhostActor(ghost, thought);
    ghost.eliteChecked = true; // keep the deterministic tint but use the sender's HP
    ghost.remotePosition = snapshot.position;
    ghost.remoteCombat = snapshot.combat;
    ghost.remoteStateTime = Clock::now();
    ghost.pendingFinish = captured;
    const u32 hp = std::max(1u, snapshot.hp);
    wr16(actor + 0xfc, hp);
    wr32(thought + 0x89c, hp);
    if (pool) {
        // Successful native creation starts with an empty generator link.
        // The real encounter remains authoritative and supplies the draw state.
        ghost.published = true;
        wr8(actor + 0xe3, (snapshot.combat & kVisibleBody) ? u8(snapshot.combat >> 8) : 0);
    }
    auto& next = scriptedSpawnOrdinals[{snapshot.room, snapshot.type}];
    next = std::max(next, (snapshot.row & ~kScriptedRow) + 1);
    if (std::getenv("LM_ONLINE_TRACE_GHOSTS"))
        log("[online] %s: room %u row %u HP %u",
            pool ? "created missing native ghost" : "joined existing ghost",
            snapshot.room, snapshot.row, snapshot.hp);
}

void resumeScriptedGhosts(Ctx& c, u32 room) {
    for (const auto& [pool, thought] : retiredReplicas) {
        if (gu::inMem1(pool) && rd32(pool) == thought && rd32(pool + 4) == 2)
            gu::call(c, 0x800ecef8, {pool});
    }
    retiredReplicas.clear();

    const auto now = Clock::now();
    for (auto item = scriptedSnapshots.begin(); item != scriptedSnapshots.end();) {
        const auto key = item->first;
        const auto snapshot = item->second;
        if (now - snapshot.received > std::chrono::milliseconds(750)) {
            missingScriptedGhosts.erase(key);
            item = scriptedSnapshots.erase(item);
            continue;
        }
        ++item;
        // This native spawn path is verified for the Antichamber's yellow
        // ghosts. Other species keep their map-specific creation paths.
        if (snapshot.room != room || room != 42 || snapshot.type != 11 ||
            snapshot.row - kScriptedRow >= 16) continue;
        if (std::any_of(ghosts.begin(), ghosts.end(), [&](const auto& entry) {
                const auto& ghost = entry.second;
                return ghost.room == room && ghost.type == snapshot.type && ghost.row == snapshot.row;
            })) {
            missingScriptedGhosts.erase(key);
            continue;
        }

        u32 candidate = 0;
        for (const auto& [thought, actor] : encounterActors) {
            if (!gu::inMem1(thought) || !gu::inMem1(actor) || rd32(thought + 0x808) != actor ||
                rd32(actor + 0x3c) != snapshot.type || rd8(actor + 0xb4) != room ||
                findGhost(thought) != ghosts.end()) continue;
            const u32 strategy = rd32(thought + 0x800);
            if (!gu::inMem1(strategy) || rd32(strategy) != 0x8034c764 ||
                rd32(strategy + 4) != thought || gu::inMem1(rd32(strategy + 0x14)) ||
                rd16(strategy + 0xe) > 5 || rd16(strategy + 0xc) != 0xffff) continue;
            candidate = thought;
            break;
        }
        if (candidate) {
            bindScriptedSnapshot(c, candidate, 0, snapshot);
            continue;
        }

        // Give the local script time to activate its own actor. If it never
        // does, ask EnManager to create the same native character as the host.
        if (snapshot.combat & (kCaptured | kDormant) || !snapshot.hp) continue;
        auto& nextAttempt = missingScriptedGhosts.try_emplace(key, now + std::chrono::milliseconds(500)).first->second;
        if (now < nextAttempt) continue;
        nextAttempt = now + std::chrono::seconds(1);
        const u32 holder = rd32(VA(0x804D8C60));
        const u32 manager = gu::inMem1(holder) ? rd32(holder + 8) : 0;
        const u32 factory = GU_SYM("fn_800E58D4__Q24Koga9EnManagerFUlPQ24Koga8ToolDatal");
        if (!gu::inMem1(manager) || !factory) continue;
        const u32 pool = gu::call(c, factory, {manager, snapshot.type, 0, u32(-1)});
        if (!gu::inMem1(pool)) continue;
        const u32 thought = rd32(pool);
        if (!gu::inMem1(thought)) continue;
        bindScriptedSnapshot(c, thought, pool, snapshot);
    }
}

void spawnRemoteGhosts(Ctx& c, u32 room) {
    for (const auto& spawn : pendingSpawns) {
        const u32 row = (spawn.row & 0x7fff) >> 7;
        const auto entry = ghostGenerators.find(row);
        if (spawn.room != room || entry == ghostGenerators.end()) continue;
        const auto generator = entry->second;
        if (generator.room != room || generator.type != spawn.type || rd32(generator.strategy + 8) != generator.actor ||
            rd32(generator.actor + 0x80c) != row || rd32(generator.actor + 0x814) != spawn.type ||
            rd32(generator.actor + 0x860) != (spawn.row & 127)) continue;
        // Reuse the native spawn action and its room, capacity and visibility checks.
        gu::call(c, 0x800c68d4, {generator.strategy});
    }
    pendingSpawns.clear();
}

void finishRemoteCaptures(Ctx& c, u32 map, u32 room) {
    for (auto& [pool, ghost] : ghosts) {
        if (!ghost.pendingFinish || ghost.room != room) continue;
        if (ghost.captured || !bindGhostActor(ghost, ghostThought(pool, ghost))) continue;
        ghost.pendingFinish = false;
        const u32 thought = ghost.thought;
        const u32 row = ghost.row;
        static const u32 event = hleAlloc(0x40, 8);
        if (!event) continue;
        ghost.captured = ghost.acknowledged = true;
        // Message 3 runs EnThought's completion path and releases its
        // encounter counters. The item drop hook skips this remote replay.
        std::memset(hostp(event), 0, 0x40);
        wr32(event, 3);
        completingRemoteThought = thought;
        const u32 result = gu::call(c, GU_SYM("fn_800C0F08"), {thought, event});
        completingRemoteThought = 0;
        log("[online] remote ghost captured: map %u, room %u, row %u, result %u, native completion %u",
            map, room, row, result, unsigned(rd8(thought + 0x904)));
        // A guest completion can change the encounter's pool records.
        return;
    }
}

void grantCaptureRewards(Ctx& c, u32 room) {
    for (auto& [pool, ghost] : ghosts) {
        if (!ghost.rewardRequested || !ghost.acknowledged || ghost.room != room) continue;
        ghost.rewardRequested = false;
        if (!ghost.rewardGranted || ghost.rewardDelivered || ghostThought(pool, ghost) != ghost.thought ||
            rd32(ghost.thought + 0x808) != ghost.actor) continue;
        ghost.rewardDelivered = true;
        Ctx saved = c;
        c.r[3] = ghost.thought;
        callOriginal(c, "fn_800E83A0__14unkEnCharacterFv");
        c = saved;
        log("[online] native capture drop granted for row %u", ghost.row);
        return;
    }
}

Client& client() {
    static Client instance;
    return instance;
}

bool localDowned() { return client().downed(); }

void refreshGuidePeer() {
    const u32 local = coop::cachedPlayer(0);
    if (gu::inMem1(local)) client().update(rd32(VA(0x804D80C8)), local);
}

}  // namespace
#endif

bool tracksTreasure([[maybe_unused]] u32 actor, [[maybe_unused]] u32 message) {
#ifdef _WIN32
    // Native Luigi messages for pickups, including loose coins, bills and gems.
    return relay() && ver::pal() && actor && actor == coop::cachedPlayer(0) &&
           rd32(VA(0x804D80C8)) == 2 &&
           (message == 19 || message == 38 || message == 39 || message == 45);
#else
    return false;
#endif
}

TreasureCounters treasureCounters(u32 actor) {
    TreasureCounters counters{};
#ifdef _WIN32
    for (size_t i = 0; i < counters.size(); ++i)
        counters[i] = rd32(actor + kTreasureOffset + u32(i) * 4);
#else
    (void)actor;
#endif
    return counters;
}

void recordTreasure([[maybe_unused]] u32 actor, [[maybe_unused]] const TreasureCounters& before) {
#ifdef _WIN32
    client().recordTreasure(before, treasureCounters(actor));
#endif
}

// PAL's actor model update consumes the selected key and frame. Substitute
// those only during model evaluation, leaving local gameplay controllers alone.
HLE(palfn_8006C954) {
#ifdef _WIN32
    const u32 actor = c.r[3];
    if (relay() && gu::inMem1(actor)) {
        const u32 type = rd32(actor + 0x3c), slot = rd32(actor + 0xc8);
        const auto now = Clock::now();
        if (type < 0x29c8 / 0x1c && slot < 160) knownMotions.emplace(type, slot);
        const bool partner = actor == coop::cachedPlayer(1);
        u32 identity = 0;
        bool renderRemoteBody = false;
        SharedGhost* remoteGhost = nullptr;
        std::array<u32, 3> savedPosition{};
        if (!partner) {
            for (auto& [key, ghost] : ghosts) {
                if (ghost.actor == actor && !ghost.captured && ghostThought(key, ghost) == ghost.thought &&
                    now - ghost.remoteStateTime < kGhostDrawHold) {
                    identity = (ghost.type << 16) | ghost.row;
                    remoteGhost = &ghost;
                    renderRemoteBody = !ghost.major && (ghost.remoteCombat & kVisibleBody);
                    if (renderRemoteBody)
                        for (u32 axis = 0; axis < 3; ++axis) {
                            const u32 field = actor + 0x44 + axis * 4;
                            savedPosition[axis] = rd32(field);
                            wr32(field, ghost.remotePosition[axis]);
                        }
                    break;
                }
            }
        }
        const u32 flags = rd32(actor + 0x40);
        if (renderRemoteBody) wr32(actor + 0x40, flags & ~0x6000u);
        const auto match = remoteMotions.find(identity);
        const bool trackedActor = (partner && livePeer && type == 0) || identity != 0;
        const RemoteMotion* motion = trackedActor && match != remoteMotions.end() ? &match->second : nullptr;
        if (motion && (motion->map != rd32(VA(0x804D80C8)) || motion->room != rd8(actor + 0xb4) ||
                       now - motion->time >= std::chrono::milliseconds(230))) motion = nullptr;
        const bool rotate = motion && motion->hasRotation;
        if (rotate && remoteGhost && !remoteGhost->tracedRotation && std::getenv("LM_ONLINE_TRACE_GHOSTS") &&
            std::any_of(motion->rotation.begin(), motion->rotation.end(), [](u16 angle) { return angle != 0; })) {
            remoteGhost->tracedRotation = true;
            log("[online] applied peer ghost rotation: room %u row %u angles %u,%u,%u",
                remoteGhost->room, remoteGhost->row, unsigned(motion->rotation[0]),
                unsigned(motion->rotation[1]), unsigned(motion->rotation[2]));
        }
        std::array<u16, 3> savedRotation{};
        if (rotate) {
            for (size_t axis = 0; axis < kActorRotationFields.size(); ++axis) {
                const u32 field = actor + kActorRotationFields[axis];
                savedRotation[axis] = rd16(field);
                wr16(field, motion->rotation[axis]);
            }
        }

        const u32 nativeFrame = rd32(actor + 0xd0);
        bool drawRemoteMotion = false;
        if (motion && motion->slot != kNoMotion && (type == 0 || knownMotions.contains({type, motion->slot}))) {
            const u32 animation = gu::call(c, 0x8006a790, {actor, motion->slot});
            if (gu::inMem1(animation) && gu::inMem1(animation + 7)) {
                drawRemoteMotion = true;
                const float lastFrame = float(rd16(animation + 4));
                wr32(actor + 0xc8, motion->slot);
                gu::wrf(actor + 0xd0, std::min(lastFrame, std::bit_cast<float>(motion->frame)));
            }
        }
        callOriginal(c, "palfn_8006C954");
        if (drawRemoteMotion) {
            wr32(actor + 0xc8, slot);
            wr32(actor + 0xd0, nativeFrame);
        }
        if (rotate)
            for (size_t axis = 0; axis < kActorRotationFields.size(); ++axis)
                wr16(actor + kActorRotationFields[axis], savedRotation[axis]);
        if (renderRemoteBody) {
            wr32(actor + 0x40, flags);
            for (u32 axis = 0; axis < 3; ++axis)
                wr32(actor + 0x44 + axis * 4, savedPosition[axis]);
        }
        return;
    }
#endif
    callOriginal(c, "palfn_8006C954");
}

HLE(palfn_80031670) {
    [[maybe_unused]] const u32 row = c.r[3];
    callOriginal(c, "palfn_80031670");
#ifdef _WIN32
    if (relay() && row < 65536 && gu::inMem1(c.r[3]) &&
        rd32(VA(0x804D80C8)) == kDecorMap)
        {
            const u32 actor = c.r[3];
            // The constructor's map table stores the model name for this placement.
            static const u32 modelName = hleAlloc(64, 4);
            gu::call(c, 0x8002f558, {0x803ba76c, row, modelName});
            const std::string_view model(gstr(modelName));
            const bool vase = model == "tubo" || model == "tubo30_1";
            furnitureActors.insert_or_assign(row, FurniturePlacement{actor, vase});
        }
#endif
}

HLE(palfn_800EB8F8) {
#ifdef _WIN32
    if (furnitureRollOverride && c.lr == 0x80032c18) {
        wr32(c.r[3], (*furnitureRollOverride)[0]);
        wr32(c.r[3] + 4, (*furnitureRollOverride)[1]);
        return;
    }
#endif
    callOriginal(c, "palfn_800EB8F8");
}

HLE(palfn_80032A04) {
#ifdef _WIN32
    const u32 actor = c.r[3], local = coop::cachedPlayer(0);
    if (relay() && !replayingFurniture && gu::inMem1(actor) && gu::inMem1(local) &&
        (c.r[4] || rd32(actor + 0x84) == 30) &&
        rd32(VA(0x804D80C8)) == kDecorMap) {
        const u32 room = rd8(local + 0xb4), row = rd32(actor + 0xbc);
        const auto placement = furnitureActors.find(row);
        if (room == rd8(actor + 0x40) && client().canShareFurniture(room) &&
            placement != furnitureActors.end() && placement->second.actor == actor &&
            !(rd32(actor + 0x8c) & 3)) {
            DecorAction action = placement->second.vase ? DecorAction::BreakVase : DecorAction::Search;
            if (c.r[5] == kScriptDropOffset) {
                if (c.lr == 0x8003813c) action = DecorAction::ScriptFinish;
                else if (c.lr == 0x80037e90) action = DecorAction::ScriptReveal;
                else action = DecorAction::Search;
            }
            const bool scripted = action == DecorAction::ScriptFinish || action == DecorAction::ScriptReveal;
            const u32 itemFlags = furnitureItemFlags(c, row);
            if ((!c.r[5] || scripted) && itemFlags && rd32(itemFlags - 4) == actor &&
                (scripted || rd16(itemFlags + 4) == 0xffff) && !(rd32(itemFlags) & 8)) {
                const DecorKey key{row, action};
                if (client().furniturePending(room, key)) return;
                FurnitureLoot loot{};
                if (rollFurnitureLoot(c, actor, loot) || action != DecorAction::Search) {
                    client().claimFurniture(room, key, loot[1]);
                    return;
                }
                furnitureRollOverride = &loot;
                callOriginal(c, "palfn_80032A04");
                furnitureRollOverride = nullptr;
                return;
            }
        }
    }
#endif
    callOriginal(c, "palfn_80032A04");
}

HLE(fn_80156E38) {
    [[maybe_unused]] const u32 strategy = c.r[3];
    callOriginal(c, "fn_80156E38");
#ifdef _WIN32
    if (relay() && gu::inMem1(strategy)) noteChest(strategy, rd8(strategy + 0x74) != 0);
#endif
}

HLE(fn_8015745C) {
    [[maybe_unused]] const u32 strategy = c.r[3];
    callOriginal(c, "fn_8015745C");
#ifdef _WIN32
    noteChest(strategy, true);
#endif
}

HLE(fn_800BADB8) {
#ifdef _WIN32
    // The PAL effect update starts its Poltergust loops through the native
    // positional sound API. Use the same interpolated position as the puppet.
    const u32 actor = c.r[3];
    std::array<u32, 3> saved{};
    if (livePeer && actor == coop::cachedPlayer(1) && gu::inMem1(actor) &&
        client().remoteSoundPosition(actor, saved)) {
        callOriginal(c, "fn_800BADB8");
        for (u32 axis = 0; axis < 3; ++axis) wr32(actor + 0x44 + 4 * axis, saved[axis]);
        return;
    }
#endif
    callOriginal(c, "fn_800BADB8");
}

HLE(fn_80189F78) {
#ifdef _WIN32
    if (relay() && !replayingVoice && luigiVoice(c.r[3])) {
        const u32 position = c.r[4];
        const u32 local = coop::cachedPlayer(0);
        const u32 puppet = coop::cachedPlayer(1);
        if (local && position == local + 0x44) client().recordVoice(local, c.r[3]);
        if (puppet && position == puppet + 0x44 && !c.r[5]) return;
    }
#endif
    callOriginal(c, "fn_80189F78");
}

HLE(fn_80164140) {
#ifdef _WIN32
    const u32 candle = c.r[3];
    if (relay() && gu::inMem1(candle)) {
        const u32 room = rd8(candle + 0x20), map = rd32(VA(0x804D80C8));
        const u32 local = coop::cachedPlayer(0), emitter = rd32(candle + 0x30);
        if (gu::inMem1(local) && rd8(local + 0xb4) == room && gu::inMem1(emitter) &&
            rd32(emitter + 0xc4) == candle) {
            std::array<u32, 3> position{rd32(candle + 0x14), rd32(candle + 0x18), rd32(candle + 0x1c)};
            const auto now = Clock::now();
            u32 before = rd8(candle + 0x10);
            for (auto& change : receivedCandles) {
                if (!change.ticket || change.applied || change.map != map || change.room != room ||
                    change.position != position || now - change.time >= std::chrono::milliseconds(200)) continue;
                change.applied = true;
                if (before < 1 || before > 4 || before == change.state) continue;
                const u16 flags = rd16(emitter + 0xbe);
                wr16(emitter + 0xbe, change.state == 1 ? flags | 2 : flags & ~2u);
                wr8(candle + 0x10, change.state);
                before = change.state;
            }
            callOriginal(c, "fn_80164140");
            const u32 after = rd8(candle + 0x10);
            if ((before == 3 && after == 4) || (before == 4 && after == 1)) {
                const auto stamp = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count();
                const u32 slot = nextSentCandle++ % sentCandles.size();
                sentCandles[slot] = {eliteHash(u32(stamp) + nextSentCandle) | 1, map, room, after, position, now};
            }
            return;
        }
    }
#endif
    callOriginal(c, "fn_80164140");
}
void onLuigiHealth([[maybe_unused]] Ctx& c) {
#ifdef _WIN32
    if (!relay() || !livePeer || s16(c.r[4]) > 0 || c.r[3] != coop::cachedPlayer(0) ||
        !gu::inMem1(c.r[3]) || s16(rd16(c.r[3] + 0xfc)) <= 0) return;
    if (client().interceptLethal(rd32(VA(0x804D80C8)), c.r[3], livePeer)) c.r[4] = 1;
#endif
}

void applyRemoteAim([[maybe_unused]] u32 actor) {
#ifdef _WIN32
    if (livePeer && actor == coop::cachedPlayer(1) && gu::inMem1(actor)) client().applyAim(actor);
#endif
}

bool holdBossIntro([[maybe_unused]] u32 map, [[maybe_unused]] u32 event) {
#ifdef _WIN32
    if (relay() && ver::pal())
        for (const auto& boss : kBossEvents)
            if (boss.map == map && boss.intro == event) return client().holdBossIntro(map, event);
#endif
    return false;
}

void keySpent([[maybe_unused]] u32 actor, [[maybe_unused]] u32 key) {
#ifdef _WIN32
    if (relay() && ver::pal() && actor == coop::cachedPlayer(0) && key < 256 &&
        rd32(VA(0x804D80C8)) == 2)
        client().keySpent(key);
#endif
}

void frame([[maybe_unused]] Ctx& c, [[maybe_unused]] u32 map, [[maybe_unused]] u32 local,
           [[maybe_unused]] u32 puppet, [[maybe_unused]] bool visible) {
#ifdef _WIN32
    if (relay()) client().updateRevive(c, map, local, visible && puppet);
    if (!puppet) { livePeer = false; return; }
    static bool wasVisible = false;
    // Keep the partner in the scene while scripted cameras own Luigi's controls.
    const bool received = local && (visible || relay()) && client().update(map, local, visible);
    if (visible && relay()) {
        const u32 room = rd8(local + 0xB4);
        if (map == 2) {
            resumeScriptedGhosts(c, room);
            spawnRemoteGhosts(c, room);
        }
        applySharedBeam(c, room);
        grantCaptureRewards(c, room);
        finishRemoteCaptures(c, map, room);
        client().playElementHits(c, map, room);
        client().applyRoomProgress(c, map, room);
        if (map == kDecorMap) client().playFurniture(c, room);
        if (map == 2) {
            client().applyKeys(c, local);
            if (ver::pal()) client().applyTreasure(local);
        }
        client().applyBossProgress(map);
    }
    const bool show = received && (visible || relay());
    if (show != wasVisible) {
        log("[online] puppet %s", show ? "visible" : "hidden");
        wasVisible = show;
    }
    livePeer = show && relay();
    if (show) {
        client().applyPose(local, puppet);
        if (livePeer && visible && !client().peerInCutscene()) client().applyAim(puppet);
    }
    if (relay() && local && visible) updateGhostTargets(local, puppet, livePeer && !client().peerInCutscene());
    if (relay()) client().playVoice(c, puppet, livePeer);
    const u32 flags = rd32(puppet + 0x40) | kStop | kNoCollision | kNoShadow;
    wr32(puppet + 0x40, livePeer ? flags & ~(kHide | kStop) : show ? flags & ~kHide : flags | kHide);
    static bool equipmentLive_ = false;
    for (u32 offset = 0x7A4; offset <= 0x7AC; offset += 4) {
        const u32 item = rd32(puppet + offset);
        if (gu::inMem1(item)) {
            const u32 bits = kHide | kStop | kNoCollision;
            if (!livePeer) wr32(item + 0x40, rd32(item + 0x40) | bits);
            else if (!equipmentLive_) wr32(item + 0x40, rd32(item + 0x40) & ~bits);
        }
    }
    equipmentLive_ = livePeer;
#endif
}

}  // namespace recomp::online
