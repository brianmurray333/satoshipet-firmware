#ifndef ECONOMY_H
#define ECONOMY_H

#include <Arduino.h>
#include "net_worker.h"

// Maximum pending spends to queue (spends are rejected when the queue is full)
#define MAX_PENDING_SPENDS 50
#define MAX_PENDING_SCORES 10

// Compact action codes for queued spends. Mapped back to the server's action
// strings ("game", "feed", ...) only when the sync payload is built.
enum SpendAction : uint8_t {
  SPEND_ACTION_OTHER = 0,
  SPEND_ACTION_GAME = 1,
  SPEND_ACTION_FEED = 2,
  SPEND_ACTION_PICKLEBALL = 3
};

// 24 bytes per entry (was 84). Persisted as-is in NVS (variable-length blob).
struct PendingSpend {
  uint8_t id[16];        // UUIDv4 raw bytes; formatted as 8-4-4-4-12 hex when sent
  int32_t amount;        // coins spent
  uint8_t action;        // SpendAction
  uint8_t synced;        // 1 if successfully synced to backend
  uint8_t reserved[2];
};

// Pet games; each has its own leaderboard on the server. Pong and Sat Fighter
// are solo only for now, and hidden until the server releases them
// (released_games.h).
enum PetGame : uint8_t { GAME_FLAPPY = 0, GAME_PICKLEBALL = 1, GAME_SATCATCHER = 2, GAME_PONG = 3, GAME_SATFIGHTER = 4 };
// Name the server uses for a game ("flappy", "pickleball", "satcatcher",
// "pong", "satfighter").
const char* petGameApiName(uint8_t game);

// 24 bytes per entry (was 52).
struct PendingGameScore {
  uint8_t id[16];        // UUIDv4 raw bytes
  int32_t score;         // game score
  uint8_t synced;        // 1 if successfully synced to backend
  uint8_t game;          // PetGame; 0 (Flappy) in entries saved before games had types
  uint8_t reserved[2];
};

// Initialize economy system (load pending spends, coin balance and pending
// game scores from NVS; migrates older storage formats).
void initEconomy();

// Spend coins locally (immediate deduction, queued for sync)
// Returns true if spend succeeded (had enough coins)
bool spendCoinsLocal(int amount, const char* action);

// Get current local coin balance
int getLocalCoins();

// Set local coin balance (called after server sync). No NVS write if unchanged.
void setLocalCoins(int coins);

// Background sync (net_worker.h): add one upload per unsynced spend to the
// batch (at most maxRequests); returns how many were added. After the batch
// ran, economyApplySpendResults() marks the accepted ones synced in RAM only
// (call clearSyncedSpends() afterwards to persist once) and returns how many.
int economyAddSpendRequests(NetBatch &batch, int maxRequests);
int economyApplySpendResults(const NetBatch &batch);

// Get count of pending (unsynced) spends
int getPendingSpendCount();

// Remove synced spends from the queue and persist (single NVS write)
void clearSyncedSpends();

// Clear all economy data: coins, queued spends and queued game scores
// (factory reset, and a pet the server unpaired)
void clearEconomyData();

// === Game Score Queueing (offline-first) ===

// Queue a game score locally (for sync when online)
// Returns true if queued successfully
bool queueGameScoreLocal(int score, uint8_t game = GAME_FLAPPY);

// The same for game scores queued while offline
int economyAddScoreRequests(NetBatch &batch, int maxRequests);
int economyApplyScoreResults(const NetBatch &batch);

// Get count of pending (unsynced) game scores
int getPendingGameScoreCount();

// Remove synced game scores from the queue and persist (single NVS write)
void clearSyncedGameScores();

#endif
