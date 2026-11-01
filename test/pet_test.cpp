// Claudinho's rules on the PC (no board needed):
//   g++ -std=c++17 -Isrc test/pet_test.cpp src/app/pet.cpp -o /tmp/pet_test && /tmp/pet_test
#include "app/pet.h"
#include <assert.h>
#include <stdio.h>

using namespace app;

static const uint32_t T0 = 1800000000u; // any epoch; hour math is passed in

int main() {
  petSeed(42);
  petReset(T0);
  assert(pet.hunger == PET_MAX && pet.stage == STAGE_BABY && pet.notify == 1);

  // 4 h awake at noon: hungrier, nobody ill, no need yet
  petTick(T0 + 4 * 3600, 16);
  assert(pet.hunger < 6000 && pet.hunger > 4500);
  assert(!pet.sick && !pet.asleep);
  assert(petMeal() == MSG_YUM && pet.meals == 1);
  pet.hunger = 9500;
  assert(petMeal() == MSG_FULL); // full: refuses

  // biscuits: none until a commit; the third within 2 h hurts
  pet.cookies = 0;
  assert(petSnack(T0) == MSG_NO_COOKIE);
  petCommit();
  petCommit();
  petCommit();
  assert(pet.cookies == 3 && pet.cookiesEarned == 3);
  uint32_t t = pet.t;
  assert(petSnack(t) == MSG_YUM && petSnack(t + 60) == MSG_YUM);
  int h = pet.health;
  assert(petSnack(t + 120) == MSG_TUMMY && pet.health < h);

  // a day paid once for staying inside the plan limit
  assert(petDayInLimit("2026-11-01") == MSG_COOKIE_DAY);
  assert(petDayInLimit("2026-11-01") == MSG_NONE);

  // bedtime 22-7: awake 22:10..23:00 with the light on -> drops off alone, badly
  petReset(T0);
  petTick(T0 + 50 * 60, 23);
  assert(pet.asleep && pet.badSleep && !pet.lightOff);
  petSleep(); // turning the light off fixes the rest
  assert(pet.lightOff && !pet.badSleep);
  // wakes once it's day and he's rested
  pet.energy = PET_MAX - 100;
  petTick(pet.t + 30 * 60, 8);
  assert(!pet.asleep);

  // neglect: 2 days without care -> ill but alive; medicine cures
  petReset(T0);
  petTick(T0 + 2 * 86400, 14);
  assert(pet.sick && pet.health >= 500);
  assert(pet.stage == STAGE_CHILD && pet.grew);
  assert(petMedicine() == MSG_CURED && !pet.sick && pet.health >= 5000);
  assert(petMedicine() == MSG_NOT_SICK);

  // a long drawer stay is capped at 3 days of decay
  petReset(T0);
  petTick(T0 + 30 * 86400, 12);
  assert(pet.t == T0 + 30 * 86400);
  assert(pet.stage == STAGE_ADULT); // the decay is capped, the age is not

  // discipline: scolding a whim raises it, giving in lowers it
  petReset(T0);
  pet.tantrum = 1;
  assert(petScold() == MSG_SCOLDED && pet.disc == 2 && !pet.tantrum);
  pet.tantrum = 1;
  assert(petGiveIn() == MSG_SPOILED && pet.disc == 1);

  // adulthood: lots of biscuits -> Guloso
  petReset(T0);
  pet.snacks = 10;
  pet.meals = 4;
  for (int d = 0; d < 5; d++) { // tended daily so he stays well
    petTick(T0 + (d + 1) * 86400, 12);
    petMeal(); petMeal(); petClean(); pet.happy = PET_MAX;
    if (pet.sick) petMedicine();
  }
  assert(pet.stage == STAGE_ADULT && pet.kind == KIND_GULOSO);
  assert(pet.ach & (1u << 5)); // "Adulto"

  // games and achievements
  petReset(T0);
  assert(petGuessDone(5) == MSG_WON && pet.guessBest == 5);
  assert(petBugsDone(3) == MSG_LOST && pet.bugBest == 3);
  petLateNight();
  petTick(T0 + 60, 12);
  assert((pet.ach & (1u << 7)) && (pet.ach & 4));

  // born on the made-up clock, then the PC's time arrives: same life, moved
  petReset(1000);
  petTick(1000 + 3600, 12);
  uint32_t nextPoop = pet.nextPoop;
  petRebase(T0);
  assert(pet.t == T0 && pet.born == T0 - 3600 && pet.nextPoop == nextPoop + (T0 - 1000 - 3600));
  petTick(T0 + 60, 12);
  assert(pet.stage == STAGE_BABY && petAgeDays(T0) == 0);

  // the agents page's bubble
  petReset(T0);
  assert(petNeed(12) == nullptr);
  pet.hunger = 1000;
  assert(petNeed(12)[0] == 'f');
  pet.hunger = PET_MAX;
  assert(petNeed(23)[0] == 's'); // bedtime

  puts("pet_test: ok");
  return 0;
}
