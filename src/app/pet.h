#pragma once
#include <stdint.h>

namespace app {

// Claudinho, the virtual pet (screens/pet.h draws it). Pure logic, no Arduino:
// driven by a clock in seconds (the PC's time once it arrives) and the local
// hour (-1 unknown), so test/pet_test.cpp runs it on the PC. Meters are
// 0..10000 (hundredths of a percent): they move a little every minute.
enum PetStage : uint8_t { STAGE_BABY, STAGE_CHILD, STAGE_ADULT };
enum PetKind : uint8_t { KIND_NONE, KIND_SENIOR, KIND_GULOSO, KIND_AGITADO };
// what the balloon says (screens/pet.cpp has the words)
enum PetMsg : uint8_t {
  MSG_NONE, MSG_YUM, MSG_FULL, MSG_TUMMY, MSG_NO_COOKIE, MSG_CLEAN, MSG_CURED,
  MSG_NOT_SICK, MSG_BREAK, MSG_COOKIE_DAY, MSG_COOKIE_COMMIT, MSG_TESTS_OK,
  MSG_TESTS_FAIL, MSG_WON, MSG_LOST, MSG_SCOLDED, MSG_SPOILED, MSG_TIRED, MSG_LOVE,
  MSG_WOKE, MSG_COUNT
};
constexpr int PET_ACH = 12;      // achievements (bits of PetData::ach)
constexpr int PET_COOKIES = 20;  // most biscuits kept
constexpr int PET_MAX = 10000;
constexpr uint32_t PET_MAGIC = 0xC1A0D001u; // bump when PetData changes

struct PetData { // persisted whole as one NVS blob ("pet")
  uint32_t magic;
  uint32_t born, t; // seconds: birth, the last minute ticked
  int16_t hunger, happy, energy, hygiene, health; // 0..PET_MAX (hunger: full = max)
  uint8_t poops, weight; // piles on the floor (0..3); weight in tenths of a kg
  uint8_t sick, asleep, lightOff, badSleep, tantrum, disc; // disc 0..5
  uint8_t stage, kind, grew; // grew: a "Cresceu!" screen is owed
  uint8_t snackN, cookies, bugBest, guessBest, goodDays, sickFreeDays, sickToday;
  uint8_t care, sound, notify, bedtime; // care 0..100; bedtime: BEDTIMES index
  uint16_t careN, meals, snacks, games, cleans, commits, testsOk, cookiesEarned, ach;
  int16_t minHealth; // today's lowest (the "7 dias bem" streak)
  uint32_t nextPoop, nextTantrum, tantrumAt, snackWin, nightSince, testsAt;
  char limitDay[11]; // the last day a biscuit came for staying in the plan limit
};
extern PetData pet;

constexpr int PET_BEDTIMES = 4; // 22-7, 23-8, 21-6, off
void petBedtime(int idx, int &from, int &to); // from < 0: off
bool petNight(int hour);

void petReset(uint32_t now);
// The PC's time arrived for a pet that lived on a made-up clock (born before
// it came): move his whole life onto the real one.
void petRebase(uint32_t now);
void petSeed(uint32_t seed); // the random source (poops, tantrums, the games)
uint32_t petRand(uint32_t n); // 0..n-1
// Advance to `now`, a minute at a time (at most 3 days: a board left in a
// drawer doesn't come back to a ruin). hour = local hour now, -1 unknown.
void petTick(uint32_t now, int hour);

// actions; each returns what the balloon says
PetMsg petMeal();
PetMsg petSnack(uint32_t now);
bool petCanPlay();
PetMsg petGuessDone(int hits);  // Pra que lado?: hits of 5
PetMsg petBugsDone(int score);  // Pega o bug
void petSleep();                // the light goes off
PetMsg petWake();               // the light comes on
PetMsg petClean();
PetMsg petMedicine();
PetMsg petCaress(uint32_t now);
PetMsg petScold();
PetMsg petGiveIn();
// from Claude
PetMsg petCommit();
PetMsg petTests(bool ok, uint32_t now);
PetMsg petDayInLimit(const char *day); // MSG_NONE if that day already paid
void petLateNight();

int petAgeDays(uint32_t now);
bool petWorried(uint32_t now); // a test failed in the last 10 min
// the most urgent need as the agents page's bubble word ("fome!"), or null
const char *petNeed(int hour);

} // namespace app
