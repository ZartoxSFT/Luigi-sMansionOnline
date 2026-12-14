#pragma once

#include "recomp/ctx.h"

#include <array>

struct PADStatus;

namespace recomp::online {
bool enabled();
bool soloEliteTest();
int smallGhostCount();
void resetGhosts();
void majorGhostSpawn(u32 thought, u32 type);
void ghostPlaced(u32 pool, u32 type, u32 row, bool major);
void ghostVacuumTick(u32 actor);
bool prepareChaunceyVolley(u32 strategy);
int ghostSuctionOwner(u32 thought);
bool waitingForRemoteCapture(u32 thought);
bool ghostCooperativePull(u32 actor);
bool remoteGhostBeam(u32 thought);
void drawGhostPass(Ctx& c);
u32 ghostDrawAlpha(u32 actor, u32 alpha);
void registerEncounterGhost(u32 thought);
void ghostEvent(u32 thought, u32 message);
void elementHit(u32 thought, u32 message);
u32 eliteColor(u32 actor);
void pad(PADStatus* pads);
void onLuigiHealth(Ctx& c);
void keySpent(u32 actor, u32 key);
using TreasureCounters = std::array<u32, 12>;
bool tracksTreasure(u32 actor, u32 message);
TreasureCounters treasureCounters(u32 actor);
void recordTreasure(u32 actor, const TreasureCounters& before);
void applyRemoteAim(u32 actor);
bool holdBossIntro(u32 map, u32 event);
void drawMarkers();
void drawGuideMap(Ctx& c, const char* hook);
void guideMapView(u32 viewMatrix);
bool guideHeadModel(u32 model);
u32 swapGuideHeadMatrices(u32 model);
bool projectGuidePoint(const float view[3], float& x, float& y);
bool remoteModel(u32 model);
extern thread_local bool drawingRemote;
extern thread_local u32 drawingElite;
u32 remoteColor();
void frame(Ctx& c, u32 map, u32 local, u32 puppet, bool visible);
}
