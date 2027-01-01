// What the lights along the front say (main/shelf/front_light.h).
#include "check.h"
#include "front_light.h"
int g_fail, g_run;
#define N 8
static put_slot_t s[N]; static put_t p; static uint32_t t;
static const put_slot_t EMPTY = {.state = PS_EMPTY}, PLAIN = {.state = PS_FULL}, UNREAD = {.state = PS_FULL, .tagged = true},
                        OURS = {.state = PS_FULL, .tagged = true, .ours = true}, OTHER = {.state = PS_FULL, .tagged = true, .other = true}, AWAY = {.state = PS_OFFLINE};
static bool after(uint32_t ms) { bool done = false; for (uint32_t e = t + ms; (int32_t)(e - t) > 0;) { t += 100; done |= put_run(&p, s, N, t); } return done; }
static front_t at(int slot) { return front_of(&p, slot, false, false); }
static void all(put_slot_t v) { for (int i = 0; i < N; i++) s[i] = v; }
static void go(bool tagged, int slot) { put_start(&p, tagged, slot, s, N, t, 0); put_run(&p, s, N, t); }
static int dark(void) { int n = 0; for (int i = 1; i <= N; i++) n += at(i) == FL_OFF; return n; }

int main(void)
{
    // At rest nothing is lit, whatever is in the slots, comes or goes: no red, and nothing to answer.
    all(OTHER); after(1000); CHECK(dark() == N); s[2] = EMPTY; after(1000); s[2] = OURS; after(60000); CHECK(dark() == N && p.step == PUT_OFF);

    // To its own slot: lit until it is there, then green for a moment, then dark.
    s[2] = EMPTY; go(true, 3); CHECK(at(3) == FL_GO && dark() == N - 1);
    after(5000); CHECK(at(3) == FL_GO); s[2] = UNREAD; CHECK(!after(500) && at(3) == FL_GO); s[2] = OURS; CHECK(after(100) && at(3) == FL_RIGHT && dark() == N - 1);
    CHECK(!after(1000) && at(3) == FL_RIGHT); CHECK(!after(3000)); CHECK(dark() == N);

    // To another: red there, the right one still lit. Taken out again, no red; then where it goes.
    s[2] = s[5] = EMPTY; go(true, 3); s[5] = UNREAD; after(1000); CHECK(at(6) == FL_OFF); s[5] = OURS; after(100); CHECK(at(6) == FL_WRONG && at(3) == FL_GO && p.wrong == 6);
    after(5000); s[5] = EMPTY; after(100); CHECK(at(6) == FL_OFF && at(3) == FL_GO && p.step == PUT_GO); s[2] = OURS; CHECK(after(100) && at(3) == FL_RIGHT); after(4000);
    // Left there, it lives there: that is the end of it.
    s[2] = s[5] = EMPTY; go(true, 3); s[5] = OURS; after(PUT_STAYS_MS - 500); CHECK(at(6) == FL_WRONG); CHECK(!after(1000)); CHECK(dark() == N && p.step == PUT_OFF); after(60000); CHECK(dark() == N);
    // It stood somewhere else when this began: not red, it is only to be moved.
    s[2] = EMPTY; s[5] = OURS; go(true, 3); after(30000); CHECK(at(6) == FL_OFF && at(3) == FL_GO); s[5] = EMPTY; after(3000); s[2] = OURS; CHECK(after(200)); after(4000);
    // Other spools come and go meanwhile.
    s[2] = s[5] = EMPTY; go(true, 3); s[5] = OTHER; after(5000); CHECK(at(6) == FL_OFF && at(3) == FL_GO); s[7] = EMPTY; after(300); s[7] = PLAIN; after(20000); CHECK(at(8) == FL_OFF && dark() == N - 1); put_start(&p, true, 3, s, N, t, 5); after(4000); CHECK(p.step == PUT_GO); after(1500); CHECK(p.step == PUT_OFF && dark() == N);

    // Its slot is full with something else, or it has none, or that board is gone: the empty one nearest to it.
    all(OTHER); s[0] = s[5] = EMPTY; go(true, 5); CHECK(p.slot == 6 && at(6) == FL_GO); go(true, 2); CHECK(p.slot == 1); go(true, 0); CHECK(p.slot == 1); go(true, 99); CHECK(p.slot == 1);
    s[0].off = true; go(true, 2); CHECK(p.slot == 6); s[5] = AWAY; s[0] = EMPTY; go(true, 6); CHECK(p.slot == 1);
    // None: it says so for a while.
    all(OTHER); go(true, 3); CHECK(p.step == PUT_NO_ROOM && dark() == N); after(PUT_FULL_MS - 200); CHECK(p.step == PUT_NO_ROOM); after(500); CHECK(p.step == PUT_OFF);
    // Somebody puts another spool in the lit one: the next.
    s[2] = s[3] = EMPTY; go(true, 3); s[2] = UNREAD; after(1000); CHECK(p.slot == 3); s[2] = OTHER; after(100); CHECK(p.slot == 4 && at(3) == FL_OFF && at(4) == FL_GO); s[3] = OURS; CHECK(after(100)); after(4000);
    // It is in its slot already.
    s[2] = OURS; go(true, 3); CHECK(p.step == PUT_DONE); after(4000); CHECK(p.step == PUT_OFF);
    // Its tag is not heard: a while later the slot being full is enough.
    s[2] = EMPTY; go(true, 3); s[2] = PLAIN; CHECK(!after(PUT_TAG_MS - 500)); CHECK(after(1000) && at(3) == FL_RIGHT); after(4000);

    // No tag on it: whatever fills the lit slot is it, unless a tag says otherwise. Another slot says nothing.
    all(OTHER); s[2] = s[3] = EMPTY; go(false, 3); s[3] = PLAIN; after(30000); CHECK(at(4) == FL_OFF && at(3) == FL_GO); s[2] = PLAIN; CHECK(after(PUT_PLAIN_MS + 200) && at(3) == FL_RIGHT); after(4000);
    s[2] = s[3] = EMPTY; go(false, 3); s[2] = UNREAD; CHECK(!after(3000)); CHECK(p.slot == 4); CHECK(!after(1000));

    // A board that restarts is silent for a moment: what stands there did not just arrive.
    all(OTHER); s[2] = EMPTY; s[5] = OURS; go(true, 3); s[5] = AWAY; after(2000); s[5] = OURS; after(1000); CHECK(at(6) == FL_OFF);
    s[2] = AWAY; after(2000); CHECK(p.slot == 3 && at(3) == FL_GO); s[2] = EMPTY; after(500); s[2] = OURS; CHECK(after(100)); after(4000);
    // The boards were numbered again: its slot is the fifth now.
    all(OTHER); s[2] = EMPTY; go(true, 3); all(AWAY); put_moved(&p, 5); after(500); CHECK(at(5) == FL_GO); all(OTHER); s[4] = EMPTY; after(500); CHECK(at(5) == FL_GO && dark() == N - 1); s[4] = OURS; CHECK(after(100)); after(4000);
    s[2] = EMPTY; s[4] = OTHER; go(true, 3); all(AWAY); put_moved(&p, 0); after(500); CHECK(p.step == PUT_GO && dark() == N); all(OTHER); s[6] = EMPTY; after(200); CHECK(at(7) == FL_GO);
    // The clock goes round.
    t = UINT32_MAX - 3000; all(OTHER); s[2] = EMPTY; go(true, 3); after(6000); CHECK(at(3) == FL_GO); after(PUT_S * 1000); CHECK(p.step == PUT_OFF);
    put_start(&p, true, 3, s, N, t, 99999); CHECK(p.end - t == PUT_S_MAX * 1000);

    // What goes over what.
    s[2] = EMPTY; go(true, 3); CHECK(front_of(&p, 3, true, false) == FL_GO && front_of(&p, 4, true, false) == FL_FIND && front_of(&p, 3, true, true) == FL_TEST);
    // Colors, and never more than the supply has, however many are lit.
    uint8_t c[3];
    front_rgb(FL_OFF, 1, 0, c); CHECK(!c[0] && !c[1] && !c[2]); front_rgb(FL_GO, 1, 5, c); CHECK(c[0] == 153 && c[1] == 153 && c[2] == 153);
    front_rgb(FL_FIND, 1, 0, c); CHECK(c[0] == 153); front_rgb(FL_FIND, 1, 4, c); CHECK(!c[0]); front_rgb(FL_WRONG, 2, 0, c); CHECK(c[0] && !c[1] && !c[2]); front_rgb(FL_RIGHT, 1, 5, c); CHECK(!c[0] && c[1] && !c[2]);
    for (int n = 1; n <= 48; n++) { CHECK(n * front_pct(n) <= FL_BUDGET); front_rgb(FL_FIND, n, 0, c); CHECK(c[0] >= 7); CHECK(front_pct(n) <= front_pct(n > 1 ? n - 1 : 1)); }
    printf("front: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
