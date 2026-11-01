#include "pet.h"
#include <string.h>

namespace app {

PetData pet;

static uint32_t g_seed = 1;
void petSeed(uint32_t seed) { g_seed = seed ? seed : 1; }
uint32_t petRand(uint32_t n) {
  g_seed ^= g_seed << 13; // xorshift32
  g_seed ^= g_seed >> 17;
  g_seed ^= g_seed << 5;
  return n ? g_seed % n : 0;
}

static const int8_t BED[PET_BEDTIMES][2] = {{22, 7}, {23, 8}, {21, 6}, {-1, -1}};
void petBedtime(int idx, int &from, int &to) {
  if (idx < 0 || idx >= PET_BEDTIMES)
    idx = 0;
  from = BED[idx][0];
  to = BED[idx][1];
}
bool petNight(int hour) {
  int from, to;
  petBedtime(pet.bedtime, from, to);
  return hour >= 0 && from >= 0 && (hour >= from || hour < to); // every window crosses midnight
}

static void add(int16_t &m, int d) {
  int v = m + d;
  m = v < 0 ? 0 : v > PET_MAX ? PET_MAX : v;
}
static void addW(int d) {
  int w = pet.weight + d;
  pet.weight = w < 5 ? 5 : w > 99 ? 99 : w;
}

void petReset(uint32_t now) {
  bool keep = pet.magic == PET_MAGIC; // the Ajustes survive a fresh egg
  uint8_t sound = pet.sound, notify = keep ? pet.notify : 1, bed = pet.bedtime;
  memset(&pet, 0, sizeof pet);
  pet.magic = PET_MAGIC;
  pet.born = pet.t = now;
  pet.hunger = pet.happy = pet.energy = pet.hygiene = pet.health = pet.minHealth = PET_MAX;
  pet.weight = 10;
  pet.disc = 1;
  pet.care = 100;
  pet.nextPoop = now + 3 * 3600;
  pet.nextTantrum = now + 5 * 3600;
  if (keep) {
    pet.sound = sound;
    pet.bedtime = bed;
  }
  pet.notify = notify;
}

void petRebase(uint32_t now) {
  uint32_t d = now - pet.t;
  uint32_t *ts[] = {&pet.born,      &pet.t,        &pet.nextPoop,   &pet.nextTantrum,
                    &pet.tantrumAt, &pet.snackWin, &pet.nightSince, &pet.testsAt};
  for (uint32_t *p : ts)
    if (*p)
      *p += d;
}

int petAgeDays(uint32_t now) { return now > pet.born ? (now - pet.born) / 86400 : 0; }

static void achieve(uint32_t now) {
  const bool got[PET_ACH] = {
      pet.commits >= 1,       pet.testsOk >= 100,      (pet.ach & 4) != 0,
      pet.goodDays >= 7,      pet.cookiesEarned >= 50, pet.stage == STAGE_ADULT,
      pet.bugBest >= 15,      pet.guessBest >= 5,      pet.disc >= 5,
      petAgeDays(now) >= 30,  pet.cleans >= 50,        pet.sickFreeDays >= 14};
  for (int i = 0; i < PET_ACH; i++)
    if (got[i])
      pet.ach |= 1u << i;
}

// one minute of the pet's life; hour = the local hour of that minute (-1 unknown)
static void minute(int hour) {
  uint32_t now = pet.t;
  bool night = petNight(hour);
  if (pet.asleep) {
    add(pet.hunger, -10);
    add(pet.hygiene, -3);
    add(pet.energy, pet.badSleep ? 10 : 21); // light on: half the rest
    if (!night && pet.energy >= PET_MAX) {   // morning, or the nap is done
      if (pet.badSleep)
        add(pet.happy, -1500);
      pet.asleep = pet.lightOff = pet.badSleep = 0;
    }
  } else {
    add(pet.hunger, -21); // full to empty in 8 h
    add(pet.happy, -17);
    add(pet.energy, -10);
    add(pet.hygiene, -7);
    if (now >= pet.nextPoop) {
      if (pet.poops < 3) {
        pet.poops++;
        add(pet.hygiene, -2500);
      }
      pet.nextPoop = now + 3 * 3600 + petRand(2 * 3600);
    }
    if (!pet.sick && !night && !pet.tantrum && now >= pet.nextTantrum) {
      if (pet.hunger > 6000) { // a tantrum with a full belly: it's whim
        pet.tantrum = 1;
        pet.tantrumAt = now;
      }
      pet.nextTantrum = now + (4 + pet.disc) * 3600 + petRand(4 * 3600);
    }
    if (pet.tantrum && now - pet.tantrumAt > 1800) { // ignored: it passes, sulking
      pet.tantrum = 0;
      add(pet.happy, -1000);
    }
    // bedtime and nobody turned the light off: he drops off on his own, badly
    pet.nightSince = night ? (pet.nightSince ? pet.nightSince : now) : 0;
    if ((pet.nightSince && now - pet.nightSince > 45 * 60) || pet.energy == 0) {
      pet.asleep = 1;
      pet.lightOff = 0;
      pet.badSleep = 1;
      pet.nightSince = 0;
    }
  }
  bool bad = pet.hunger < 2000 || pet.hygiene < 2500 || pet.happy < 1500 || pet.poops >= 3;
  add(pet.health, pet.sick ? -5 : bad ? -14 : 7);
  if (pet.health < 500)
    pet.health = 500; // he never dies: he waits, ill, for you
  if (!pet.sick && pet.health < 4000)
    pet.sick = pet.sickToday = 1;
  if (pet.health < pet.minHealth)
    pet.minHealth = pet.health;

  uint32_t life = now - pet.born;
  if (life % 3600 == 0) { // hourly: the care score, a slow average
    int avg = (pet.hunger + pet.happy + pet.energy + pet.hygiene + pet.health) / 500;
    int n = pet.careN < 167 ? pet.careN : 167; // about a week
    pet.care = (pet.care * n + avg) / (n + 1);
    if (pet.careN < 0xFFFF)
      pet.careN++;
  }
  if (life % 86400 == 0) { // a day of life: the streaks
    pet.goodDays = pet.minHealth >= 4000 ? (pet.goodDays < 255 ? pet.goodDays + 1 : 255) : 0;
    pet.sickFreeDays = !pet.sickToday ? (pet.sickFreeDays < 255 ? pet.sickFreeDays + 1 : 255) : 0;
    pet.minHealth = pet.health;
    pet.sickToday = pet.sick;
  }
  int age = petAgeDays(now);
  uint8_t st = age >= 5 ? STAGE_ADULT : age >= 2 ? STAGE_CHILD : STAGE_BABY;
  if (st > pet.stage) {
    pet.stage = st;
    pet.grew = 1;
    if (st == STAGE_ADULT) // how he was raised picks who he becomes
      pet.kind = pet.snacks * 2 > pet.meals                ? KIND_GULOSO
                 : pet.games > pet.meals || pet.disc < 3 ? KIND_AGITADO
                                                         : KIND_SENIOR;
  }
}

void petTick(uint32_t now, int hour) {
  if (now <= pet.t)
    return;
  if (now - pet.t > 3 * 86400)
    pet.t = now - 3 * 86400;
  while (now - pet.t >= 60) {
    pet.t += 60;
    int h = -1;
    if (hour >= 0) { // the hour of that minute, counted back from now's
      long m = ((long)hour * 60 - (long)(now - pet.t) / 60) % 1440;
      h = (m + 1440) % 1440 / 60;
    }
    minute(h);
  }
  achieve(now);
}

PetMsg petMeal() {
  if (pet.hunger >= 9000)
    return MSG_FULL;
  add(pet.hunger, 4000);
  addW(1);
  pet.meals++;
  return MSG_YUM;
}

PetMsg petSnack(uint32_t now) {
  if (!pet.cookies)
    return MSG_NO_COOKIE;
  pet.cookies--;
  pet.snacks++;
  add(pet.happy, 2000);
  add(pet.hunger, 1000);
  addW(2);
  if (now - pet.snackWin > 2 * 3600) {
    pet.snackWin = now;
    pet.snackN = 0;
  }
  if (++pet.snackN >= 3) { // the third in two hours
    add(pet.health, -1500);
    add(pet.happy, -1000);
    return MSG_TUMMY;
  }
  return MSG_YUM;
}

bool petCanPlay() { return !pet.asleep && !pet.sick && pet.energy >= 1500; }

static void played() {
  pet.games++;
  add(pet.energy, -1000);
  add(pet.hunger, -500);
  addW(-1);
}

PetMsg petGuessDone(int hits) {
  played();
  if (hits > pet.guessBest)
    pet.guessBest = hits;
  add(pet.happy, hits >= 3 ? 2500 : 800);
  return hits >= 3 ? MSG_WON : MSG_LOST;
}

PetMsg petBugsDone(int score) {
  played();
  if (score > pet.bugBest)
    pet.bugBest = score > 255 ? 255 : score;
  int joy = 800 + score * 150;
  add(pet.happy, joy > 3000 ? 3000 : joy);
  return score >= 8 ? MSG_WON : MSG_LOST;
}

void petSleep() {
  pet.asleep = pet.lightOff = 1;
  pet.badSleep = 0;
  pet.nightSince = 0;
}

PetMsg petWake() {
  if (!pet.asleep)
    return MSG_NONE;
  bool early = pet.energy < 8000; // woken before he's rested: grumpy
  pet.asleep = pet.lightOff = pet.badSleep = 0;
  if (early)
    add(pet.happy, -1000);
  return early ? MSG_WOKE : MSG_NONE;
}

PetMsg petClean() {
  pet.poops = 0;
  pet.hygiene = PET_MAX;
  pet.cleans++;
  return MSG_CLEAN;
}

PetMsg petMedicine() {
  if (!pet.sick)
    return MSG_NOT_SICK;
  pet.sick = 0;
  add(pet.health, 2500);
  if (pet.health < 5000) // or the next minute makes him ill again
    pet.health = 5000;
  add(pet.happy, -500);
  return MSG_CURED;
}

PetMsg petCaress(uint32_t now) {
  static uint32_t last = 0;
  if (!last || now - last > 20)
    add(pet.happy, 300);
  last = now;
  return MSG_LOVE;
}

PetMsg petScold() {
  if (!pet.tantrum)
    return MSG_NONE;
  pet.tantrum = 0;
  if (pet.disc < 5)
    pet.disc++;
  add(pet.happy, -300);
  return MSG_SCOLDED;
}

PetMsg petGiveIn() {
  pet.tantrum = 0;
  if (pet.disc > 0)
    pet.disc--;
  if (pet.cookies) {
    pet.cookies--;
    pet.snacks++;
    add(pet.happy, 1500);
  }
  return MSG_SPOILED;
}

static bool earn() {
  if (pet.cookies >= PET_COOKIES)
    return false;
  pet.cookies++;
  pet.cookiesEarned++;
  return true;
}

PetMsg petCommit() {
  pet.commits++;
  earn();
  return MSG_COOKIE_COMMIT;
}

PetMsg petTests(bool ok, uint32_t now) {
  if (!ok) {
    pet.testsAt = now;
    return MSG_TESTS_FAIL;
  }
  static uint32_t cheered = 0;
  pet.testsOk++;
  pet.testsAt = 0; // relief
  if (!cheered || now - cheered > 600) {
    cheered = now;
    add(pet.happy, 500);
  }
  return MSG_TESTS_OK;
}

PetMsg petDayInLimit(const char *day) {
  if (!day || strlen(day) != 10 || !strcmp(day, pet.limitDay))
    return MSG_NONE;
  memcpy(pet.limitDay, day, 11);
  earn();
  return MSG_COOKIE_DAY;
}

void petLateNight() { pet.ach |= 4; }

bool petWorried(uint32_t now) { return pet.testsAt && now - pet.testsAt < 600; }

const char *petNeed(int hour) {
  if (pet.asleep)
    return nullptr;
  if (pet.sick)
    return "doente!";
  if (pet.tantrum)
    return "birra!";
  if (pet.hunger < 3000)
    return "fome!";
  if (pet.hygiene < 3000 || (pet.poops && pet.hygiene < 6000))
    return "sujo!";
  if (petNight(hour) || pet.energy < 2000)
    return "sono!";
  if (pet.happy < 2500)
    return "tédio!";
  return nullptr;
}

} // namespace app
